// commands.cpp
// Implementazione dei comandi HTTP: dispatch ordinato, auth (header + path
// legacy), recording, status JSON, lista scene, setter scena studio-aware.
//
// Regole rispettate:
//  - Endpoint che cambiano stato -> obs_queue_task(OBS_TASK_UI, ..., wait=false).
//  - Endpoint di lettura -> obs_queue_task(OBS_TASK_UI, ..., wait=true): popola
//    una struct sul thread UI, poi serializza sul thread HTTP.
//  - JSON costruito con obs_data_t (niente librerie esterne).
//  - Mai loggare il token in chiaro.

#include "commands.hpp"
#include "watchdog.hpp"

#include <obs.h>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <obs-data.h>
#include <util/config-file.h>
#include <util/base.h>
#include <util/bmem.h>

#include <chrono>
#include <fstream>
#include <memory>
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#pragma comment(lib, "pdh.lib")
#endif

static const char *CONFIG_SECTION = "OBSWebRemote";

// Definito (con linkage C) in plugin-support.c, generato dal build.
extern "C" const char *PLUGIN_VERSION;

// =====================================================================
// Tracking durate stream/record via eventi frontend.
// Eventi e task di /status girano entrambi sul thread UI -> nessun lock.
// =====================================================================
static bool                          g_stream_running = false;
static bool                          g_record_running = false;
static std::chrono::steady_clock::time_point g_stream_start{};
static std::chrono::steady_clock::time_point g_record_start{};

void commands_on_frontend_event(int ev)
{
	switch (ev) {
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		g_stream_start   = std::chrono::steady_clock::now();
		g_stream_running = true;
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		g_stream_running = false;
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
		g_record_start   = std::chrono::steady_clock::now();
		g_record_running = true;
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
		g_record_running = false;
		break;
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		// Best-effort: se all'avvio del plugin stream/record sono gia'
		// attivi, parti a contare da adesso (lo start reale e' ignoto).
		if (obs_frontend_streaming_active()) {
			g_stream_start   = std::chrono::steady_clock::now();
			g_stream_running = true;
		}
		if (obs_frontend_recording_active()) {
			g_record_start   = std::chrono::steady_clock::now();
			g_record_running = true;
		}
		break;
	default:
		break;
	}
}

static long long elapsed_sec(bool running,
			     std::chrono::steady_clock::time_point start)
{
	if (!running)
		return 0;
	auto d = std::chrono::steady_clock::now() - start;
	return std::chrono::duration_cast<std::chrono::seconds>(d).count();
}

// =====================================================================
// Callback eseguite sul thread UI di OBS (sicuro chiamare l'API frontend).
// =====================================================================
static void do_stream_start(void *)
{
	if (!obs_frontend_streaming_active())
		obs_frontend_streaming_start();
}

static void do_stream_stop(void *)
{
	if (obs_frontend_streaming_active())
		obs_frontend_streaming_stop();
}

static void do_record_start(void *)
{
	if (!obs_frontend_recording_active())
		obs_frontend_recording_start();
}

static void do_record_stop(void *)
{
	if (obs_frontend_recording_active())
		obs_frontend_recording_stop();
}

static void do_replay_start(void *)
{
	if (!obs_frontend_replay_buffer_active())
		obs_frontend_replay_buffer_start();
}

static void do_replay_stop(void *)
{
	if (obs_frontend_replay_buffer_active())
		obs_frontend_replay_buffer_stop();
}

static void do_replay_save(void *)
{
	if (obs_frontend_replay_buffer_active())
		obs_frontend_replay_buffer_save();
}

static void do_watchdog_on(void *)
{
	watchdog_set_enabled(true);
}

static void do_watchdog_off(void *)
{
	watchdog_set_enabled(false);
}

struct StatusResult {
	bool        streaming     = false;
	bool        recording     = false;
	bool        replay_buffer = false;
	bool        studio_mode   = false;
	std::string current_scene;
	long long   stream_sec = 0;
	long long   record_sec = 0;
};

static void fill_status(void *param)
{
	auto *r          = static_cast<StatusResult *>(param);
	r->streaming     = obs_frontend_streaming_active();
	r->recording     = obs_frontend_recording_active();
	r->replay_buffer = obs_frontend_replay_buffer_active();
	r->studio_mode   = obs_frontend_preview_program_mode_active();

	obs_source_t *scene = obs_frontend_get_current_scene();
	if (scene) {
		const char *name = obs_source_get_name(scene);
		if (name)
			r->current_scene = name;
		obs_source_release(scene);
	}

	r->stream_sec = elapsed_sec(g_stream_running, g_stream_start);
	r->record_sec = elapsed_sec(g_record_running, g_record_start);
}

struct ScenesResult {
	std::vector<std::string> names;
	std::string              current;
};

static void fill_scenes(void *param)
{
	auto *r = static_cast<ScenesResult *>(param);

	struct obs_frontend_source_list list = {};
	obs_frontend_get_scenes(&list);
	for (size_t i = 0; i < list.sources.num; i++) {
		const char *name = obs_source_get_name(list.sources.array[i]);
		if (name)
			r->names.emplace_back(name);
	}
	obs_frontend_source_list_free(&list);

	obs_source_t *cur = obs_frontend_get_current_scene();
	if (cur) {
		const char *name = obs_source_get_name(cur);
		if (name)
			r->current = name;
		obs_source_release(cur);
	}
}

struct SceneReq {
	std::string name;
	std::string mode; // "auto" | "preview_only"
};

static void do_set_scene(void *param)
{
	std::unique_ptr<SceneReq> req(static_cast<SceneReq *>(param));

	const bool    studio = obs_frontend_preview_program_mode_active();
	obs_source_t *src    = obs_get_source_by_name(req->name.c_str());

	if (src && obs_scene_from_source(src)) {
		if (!studio) {
			obs_frontend_set_current_scene(src);
		} else {
			obs_frontend_set_current_preview_scene(src);
			// "auto" (default) transiziona in program; "preview_only"
			// lascia la scena solo in preview.
			if (req->mode != "preview_only")
				obs_frontend_preview_program_trigger_transition();
		}
		blog(LOG_INFO,
		     "[web-remote] scene -> '%s' (studio=%d mode=%s)",
		     req->name.c_str(), studio ? 1 : 0, req->mode.c_str());
	} else {
		blog(LOG_WARNING, "[web-remote] scena non trovata: '%s'",
		     req->name.c_str());
	}

	if (src)
		obs_source_release(src);
}

static std::string scene_switch_mode_from_config()
{
	config_t *cfg = obs_frontend_get_user_config();
	if (cfg) {
		const char *m =
			config_get_string(cfg, CONFIG_SECTION, "SceneSwitchMode");
		if (m && *m)
			return m;
	}
	return "auto";
}

// =====================================================================
// Handler HTTP (girano sul worker thread di httplib).
// =====================================================================
static void h_stream_start(const httplib::Request &, httplib::Response &res)
{
	obs_queue_task(OBS_TASK_UI, do_stream_start, nullptr, false);
	res.set_content("OK", "text/plain");
}

static void h_stream_stop(const httplib::Request &, httplib::Response &res)
{
	obs_queue_task(OBS_TASK_UI, do_stream_stop, nullptr, false);
	res.set_content("OK", "text/plain");
}

static void h_record_start(const httplib::Request &, httplib::Response &res)
{
	obs_queue_task(OBS_TASK_UI, do_record_start, nullptr, false);
	res.set_content("OK", "text/plain");
}

static void h_record_stop(const httplib::Request &, httplib::Response &res)
{
	obs_queue_task(OBS_TASK_UI, do_record_stop, nullptr, false);
	res.set_content("OK", "text/plain");
}

static void h_replay_start(const httplib::Request &, httplib::Response &res)
{
	obs_queue_task(OBS_TASK_UI, do_replay_start, nullptr, false);
	res.set_content("OK", "text/plain");
}

static void h_replay_stop(const httplib::Request &, httplib::Response &res)
{
	obs_queue_task(OBS_TASK_UI, do_replay_stop, nullptr, false);
	res.set_content("OK", "text/plain");
}

static void h_replay_save(const httplib::Request &, httplib::Response &res)
{
	obs_queue_task(OBS_TASK_UI, do_replay_save, nullptr, false);
	res.set_content("OK", "text/plain");
}

// Endpoint protetto "no-op": raggiunto solo se l'auth wrapper ha validato il
// token. Serve a HA per verificare il token in fase di aggiunta/riconfigura.
static void h_auth_check(const httplib::Request &, httplib::Response &res)
{
	res.set_content("{\"ok\":true}", "application/json");
}

static void h_watchdog_on(const httplib::Request &, httplib::Response &res)
{
	obs_queue_task(OBS_TASK_UI, do_watchdog_on, nullptr, false);
	res.set_content("OK", "text/plain");
}

static void h_watchdog_off(const httplib::Request &, httplib::Response &res)
{
	obs_queue_task(OBS_TASK_UI, do_watchdog_off, nullptr, false);
	res.set_content("OK", "text/plain");
}

static void h_status(const httplib::Request &, httplib::Response &res)
{
	StatusResult r;
	obs_queue_task(OBS_TASK_UI, fill_status, &r, true);

	obs_data_t *d = obs_data_create();
	obs_data_set_bool(d, "streaming", r.streaming);
	obs_data_set_bool(d, "recording", r.recording);
	obs_data_set_bool(d, "replay_buffer_active", r.replay_buffer);
	obs_data_set_bool(d, "studio_mode", r.studio_mode);
	obs_data_set_string(d, "current_scene", r.current_scene.c_str());
	obs_data_set_int(d, "stream_duration_sec", r.stream_sec);
	obs_data_set_int(d, "record_duration_sec", r.record_sec);
	obs_data_set_string(d, "version", PLUGIN_VERSION);

	res.set_content(obs_data_get_json(d), "application/json");
	obs_data_release(d);
}

static void h_scenes(const httplib::Request &, httplib::Response &res)
{
	ScenesResult r;
	obs_queue_task(OBS_TASK_UI, fill_scenes, &r, true);

	obs_data_t       *d   = obs_data_create();
	obs_data_array_t *arr = obs_data_array_create();
	for (const auto &name : r.names) {
		obs_data_t *item = obs_data_create();
		obs_data_set_string(item, "name", name.c_str());
		obs_data_array_push_back(arr, item);
		obs_data_release(item);
	}
	obs_data_set_array(d, "scenes", arr);
	obs_data_set_string(d, "current_scene", r.current.c_str());

	res.set_content(obs_data_get_json(d), "application/json");
	obs_data_array_release(arr);
	obs_data_release(d);
}

static void h_scene_set(const httplib::Request &req, httplib::Response &res)
{
	// httplib decodifica gia' i query param (spazi/accenti URL-encoded).
	std::string name = req.get_param_value("name");
	if (name.empty()) {
		res.status = 400;
		res.set_content("missing 'name' query param", "text/plain");
		return;
	}

	std::string mode = req.get_param_value("mode");
	if (mode.empty())
		mode = scene_switch_mode_from_config();

	// wait=false: passiamo i dati su heap, il task li libera (unique_ptr).
	obs_queue_task(OBS_TASK_UI, do_set_scene,
		       new SceneReq{std::move(name), std::move(mode)}, false);
	res.set_content("OK", "text/plain");
}

// =====================================================================
// Metriche di sistema dell'INTERO PC (non quelle interne di OBS).
// CPU% e GPU% via PDH (contatori inglesi -> indipendenti dalla lingua di
// Windows); RAM via GlobalMemoryStatusEx. I contatori "%" PDH richiedono due
// campioni: una sola query con ~100ms tra i due CollectQueryData.
// =====================================================================
struct SystemMetrics {
	double    cpu_percent   = 0.0;
	double    gpu_percent   = 0.0;
	int       ram_percent   = 0;
	long long ram_used_mb   = 0;
	long long ram_total_mb  = 0;
	bool      gpu_available = false;
};

#ifdef _WIN32
static SystemMetrics get_system_metrics()
{
	SystemMetrics m;

	MEMORYSTATUSEX ms{};
	ms.dwLength = sizeof(ms);
	if (GlobalMemoryStatusEx(&ms)) {
		m.ram_percent  = (int)ms.dwMemoryLoad;
		m.ram_total_mb = (long long)(ms.ullTotalPhys / (1024ull * 1024ull));
		m.ram_used_mb  = (long long)((ms.ullTotalPhys - ms.ullAvailPhys) /
					     (1024ull * 1024ull));
	}

	PDH_HQUERY query = nullptr;
	if (PdhOpenQuery(nullptr, 0, &query) != ERROR_SUCCESS)
		return m;

	PDH_HCOUNTER cpu = nullptr, gpu = nullptr;
	bool have_cpu = PdhAddEnglishCounterW(
		query, L"\\Processor(_Total)\\% Processor Time", 0, &cpu) ==
		ERROR_SUCCESS;
	bool have_gpu = PdhAddEnglishCounterW(
		query, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0,
		&gpu) == ERROR_SUCCESS;

	PdhCollectQueryData(query);
	Sleep(100);
	PdhCollectQueryData(query);

	if (have_cpu) {
		PDH_FMT_COUNTERVALUE v{};
		if (PdhGetFormattedCounterValue(cpu, PDH_FMT_DOUBLE, nullptr,
						&v) == ERROR_SUCCESS) {
			m.cpu_percent = v.doubleValue;
			if (m.cpu_percent < 0.0) m.cpu_percent = 0.0;
			if (m.cpu_percent > 100.0) m.cpu_percent = 100.0;
		}
	}

	if (have_gpu) {
		DWORD size = 0, count = 0;
		PDH_STATUS st = PdhGetFormattedCounterArrayW(
			gpu, PDH_FMT_DOUBLE, &size, &count, nullptr);
		if (st == PDH_MORE_DATA && size > 0) {
			std::vector<BYTE> buf(size);
			auto *items =
				reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(
					buf.data());
			if (PdhGetFormattedCounterArrayW(gpu, PDH_FMT_DOUBLE,
							 &size, &count,
							 items) == ERROR_SUCCESS) {
				m.gpu_available = true;
				double total = 0.0;
				for (DWORD i = 0; i < count; ++i)
					if (items[i].FmtValue.CStatus ==
					    PDH_CSTATUS_VALID_DATA)
						total += items[i].FmtValue.doubleValue;
				if (total < 0.0) total = 0.0;
				if (total > 100.0) total = 100.0;
				m.gpu_percent = total;
			}
		}
	}

	PdhCloseQuery(query);
	return m;
}
#else
static SystemMetrics get_system_metrics() { return SystemMetrics{}; }
#endif

static void h_system(const httplib::Request &, httplib::Response &res)
{
	SystemMetrics m = get_system_metrics();

	obs_data_t *d = obs_data_create();
	obs_data_set_double(d, "cpu_percent",
			    std::round(m.cpu_percent * 100.0) / 100.0);
	obs_data_set_double(d, "gpu_percent",
			    std::round(m.gpu_percent * 100.0) / 100.0);
	obs_data_set_int(d, "ram_percent", m.ram_percent);
	obs_data_set_int(d, "ram_used_mb", m.ram_used_mb);
	obs_data_set_int(d, "ram_total_mb", m.ram_total_mb);
	obs_data_set_bool(d, "gpu_available", m.gpu_available);

	res.set_content(obs_data_get_json(d), "application/json");
	obs_data_release(d);
}

// =====================================================================
// Pagine statiche (GET /, GET /help.html): sola lettura, niente token.
// Vivono in data/*.html e sono lette a OGNI richiesta: modificarle NON
// richiede ricompilare ne' riavviare OBS. Il fallback serve solo se il file
// manca, cosi' la rotta non si rompe mai.
// =====================================================================
static void serve_module_file(httplib::Response &res, const char *filename,
			      const char *fallback)
{
	std::string html;

	char *path = obs_module_file(filename);
	if (path) {
		std::ifstream f(path, std::ios::binary);
		if (f) {
			std::ostringstream ss;
			ss << f.rdbuf();
			html = ss.str();
		}
		bfree(path);
	}

	if (html.empty())
		html = fallback;

	res.set_content(html, "text/html; charset=utf-8");
}

static void h_dashboard(const httplib::Request &, httplib::Response &res)
{
	serve_module_file(
		res, "dashboard.html",
		"<!doctype html><meta charset=utf-8>"
		"<title>OBS WebRemote</title>"
		"<body style=\"font-family:sans-serif;padding:2rem\">"
		"<h1>Dashboard non disponibile</h1>"
		"<p>File <code>dashboard.html</code> non trovato nella cartella "
		"<code>data/</code> del plugin. Reinstalla il pacchetto.</p>");
}

static void h_help_html(const httplib::Request &, httplib::Response &res)
{
	serve_module_file(
		res, "help.html",
		"<!doctype html><meta charset=utf-8>"
		"<title>OBS WebRemote</title>"
		"<body style=\"font-family:sans-serif;padding:2rem\">"
		"<h1>Help non disponibile</h1>"
		"<p>File <code>help.html</code> non trovato nella cartella "
		"<code>data/</code> del plugin. L'elenco comandi resta "
		"disponibile in JSON su <code>/help</code>.</p>");
}

// Forward declaration: kRoutes[] ne prende l'indirizzo; il corpo (che itera
// kRoutes) e' definito dopo il namespace.
static void h_help(const httplib::Request &, httplib::Response &res);

// =====================================================================
// Refactor A — Dispatch table + Refactor B — Auth.
// =====================================================================
namespace {

using HandlerFn = void (*)(const httplib::Request &, httplib::Response &);

enum class HttpMethod { GET, POST };

struct Route {
	HttpMethod  method;
	const char *action;      // suffisso dopo il token opzionale ("" = root /)
	HandlerFn   fn;
	bool        open;        // true = lettura aperta, nessun token richiesto
	const char *description; // cosa fa, una riga
	const char *params;      // parametri attesi ("" se nessuno)
};

// UNICA FONTE DI VERITA' del routing E della pagina di help (/help, /help.html
// iterano questa tabella). Aggiungere una rotta qui la rende automaticamente
// instradata E documentata: nessun HTML/doc da toccare.
//
// ORDINE SIGNIFICATIVO: httplib usa la PRIMA rotta che matcha (regex). Le
// azioni "record/start" e "record/stop" devono precedere "start"/"stop":
// il pattern di "start" (token opzionale + "/start") matcha anche
// "/record/start" catturando token="record". Mettendo le record-route prima,
// vincono loro per quel path.
//
// open=true SOLO sugli endpoint di lettura (status, scenes, help, pagine): la
// dashboard/help li consumano senza token (opzione A, letture aperte sulla
// LAN). I comandi che cambiano stato restano protetti.
const Route kRoutes[] = {
	{HttpMethod::POST, "record/start", h_record_start, false,
	 "Avvia la registrazione", ""},
	{HttpMethod::POST, "record/stop", h_record_stop, false,
	 "Ferma la registrazione", ""},
	{HttpMethod::POST, "watchdog/on", h_watchdog_on, false,
	 "Abilita il watchdog IP-camera (effetto immediato)", ""},
	{HttpMethod::POST, "watchdog/off", h_watchdog_off, false,
	 "Disabilita il watchdog IP-camera (effetto immediato)", ""},
	{HttpMethod::POST, "replay/start", h_replay_start, false,
	 "Avvia il replay buffer", ""},
	{HttpMethod::POST, "replay/stop", h_replay_stop, false,
	 "Ferma il replay buffer", ""},
	{HttpMethod::POST, "replay/save", h_replay_save, false,
	 "Salva la clip del replay buffer", ""},
	{HttpMethod::POST, "start", h_stream_start, false,
	 "Avvia lo streaming", ""},
	{HttpMethod::POST, "stop", h_stream_stop, false,
	 "Ferma lo streaming", ""},
	{HttpMethod::POST, "scene", h_scene_set, false,
	 "Cambia la scena corrente (studio-mode aware)",
	 "name (query, URL-encoded); mode (query, opzionale: auto|preview_only)"},
	{HttpMethod::GET, "status", h_status, true,
	 "Stato corrente di OBS in JSON", ""},
	{HttpMethod::GET, "scenes", h_scenes, true,
	 "Elenco scene e scena corrente in JSON", ""},
	{HttpMethod::GET, "system", h_system, true,
	 "Uso risorse del PC: CPU/RAM/GPU in JSON", ""},
	{HttpMethod::GET, "auth/check", h_auth_check, false,
	 "Verifica il token: 200 se valido, 403 altrimenti", ""},
	{HttpMethod::GET, "help", h_help, true,
	 "Elenco comandi in JSON (auto-generato da questa tabella)", ""},
	{HttpMethod::GET, "", h_dashboard, true,
	 "Dashboard di stato (HTML, sola lettura)", ""},
	{HttpMethod::GET, "help.html", h_help_html, true,
	 "Pagina di help dei comandi (HTML, auto-generata)", ""},
};

} // namespace

// GET /help — descrive l'API iterando kRoutes[] (unica fonte). Aperto, JSON.
// NON espone mai il token: solo se un comando lo richiede e come si passa.
static void h_help(const httplib::Request &, httplib::Response &res)
{
	obs_data_t       *root = obs_data_create();
	obs_data_array_t *arr  = obs_data_array_create();

	for (const auto &r : kRoutes) {
		obs_data_t *item = obs_data_create();
		obs_data_set_string(item, "method",
				    r.method == HttpMethod::GET ? "GET" : "POST");
		std::string path = std::string("/") + r.action;
		obs_data_set_string(item, "path", path.c_str());
		obs_data_set_bool(item, "auth_required", !r.open);
		obs_data_set_string(item, "description",
				    r.description ? r.description : "");
		obs_data_set_string(item, "params", r.params ? r.params : "");
		obs_data_array_push_back(arr, item);
		obs_data_release(item);
	}

	obs_data_set_array(root, "commands", arr);
	res.set_content(obs_data_get_json(root), "application/json");
	obs_data_array_release(arr);
	obs_data_release(root);
}

// --- Basic auth opzionale per le sole PAGINE web (dashboard, help.html) -------
// Le API JSON (/status, /scenes, /system, /help) restano SEMPRE aperte:
// l'integrazione Home Assistant le consuma senza credenziali. La password (se
// impostata) protegge solo le pagine HTML pensate per il browser.
static std::string base64_decode(const std::string &in)
{
	static const std::string chars =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	int T[256];
	for (int i = 0; i < 256; ++i)
		T[i] = -1;
	for (int i = 0; i < 64; ++i)
		T[(unsigned char)chars[i]] = i;

	std::string out;
	int val = 0, valb = -8;
	for (unsigned char c : in) {
		if (T[c] == -1)
			break;
		val = (val << 6) + T[c];
		valb += 6;
		if (valb >= 0) {
			out.push_back(char((val >> valb) & 0xFF));
			valb -= 8;
		}
	}
	return out;
}

static bool basic_auth_ok(const httplib::Request &req,
			  const std::string &password)
{
	std::string h = req.get_header_value("Authorization");
	const std::string prefix = "Basic ";
	if (h.compare(0, prefix.size(), prefix) != 0)
		return false;
	std::string decoded = base64_decode(h.substr(prefix.size()));
	auto colon = decoded.find(':');
	std::string supplied =
		(colon == std::string::npos) ? decoded : decoded.substr(colon + 1);
	return supplied == password;
}

void register_http_commands(httplib::Server &svr, std::string token,
			    std::string web_password)
{
	// Avvolge un handler di PAGINA web con Basic auth; password vuota = aperto.
	auto with_page_auth = [web_password](HandlerFn fn) {
		return [web_password, fn](const httplib::Request &req,
					  httplib::Response &res) {
			if (!web_password.empty() &&
			    !basic_auth_ok(req, web_password)) {
				res.status = 401;
				res.set_header("WWW-Authenticate",
					       "Basic realm=\"OBS WebRemote\"");
				res.set_content("authentication required",
						"text/plain");
				return;
			}
			fn(req, res);
		};
	};

	for (const auto &r : kRoutes) {
		HandlerFn fn = r.fn;

		// Root: rotta esatta "/" (la dashboard). Protetta dalla password web.
		if (r.action[0] == '\0') {
			svr.Get("/", with_page_auth(fn));
			continue;
		}

		// Token nel path OPZIONALE: matcha sia "/<token>/<action>"
		// (legacy) sia "/<action>" (auth via header X-Auth-Token).
		// Il gruppo catturato (eventuale token) finisce in matches[1].
		std::string pattern =
			std::string("(?:/([^/]+))?/") + r.action;

		if (r.open) {
			// help.html e' una pagina web -> protetta dalla password;
			// le altre letture (JSON) restano aperte.
			const bool is_page =
				std::string(r.action) == "help.html";
			if (r.method == HttpMethod::GET)
				svr.Get(pattern,
					is_page ? with_page_auth(fn)
						: httplib::Server::Handler(fn));
			else
				svr.Post(pattern, fn);
			continue;
		}

		auto wrapped = [token, fn](const httplib::Request &req,
					   httplib::Response &res) {
			// Header preferito; fallback al token nel path (legacy).
			std::string supplied =
				req.get_header_value("X-Auth-Token");
			if (supplied.empty() && req.matches.size() > 1)
				supplied = req.matches[1].str();

			if (supplied.empty() || supplied != token) {
				res.status = 403;
				res.set_content("forbidden", "text/plain");
				return;
			}
			fn(req, res);
		};

		if (r.method == HttpMethod::GET)
			svr.Get(pattern, wrapped);
		else
			svr.Post(pattern, wrapped);
	}
}

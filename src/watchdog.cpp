// watchdog.cpp
// Implementazione del watchdog IP-camera (vedi watchdog.hpp e lo spec di design).
//
// Architettura (riassunto):
//  - QTimer sul thread UI: a ogni tick enumera le "vlc_source", estrae gli URL
//    di rete dalla playlist, ricava (host, porta) e consegna l'elenco host unico
//    al thread worker. Tutte le chiamate obs_source_* girano sul thread UI.
//  - Thread worker: esegue SOLO i probe TCP (connect non bloccante + select),
//    poi rimanda i risultati al thread UI con obs_queue_task(OBS_TASK_UI).
//  - Thread UI (alla consegna risultati): macchina a stati anti-flap per host,
//    rilevamento del fronte down->up, guardia anti-loop per-sorgente, e il
//    restart vero e proprio (obs_source_update con le settings correnti).
//
// Niente lock sulle mappe di stato: vengono toccate solo dal thread UI (tick +
// consegna risultati, entrambi serializzati sul medesimo thread). L'unico dato
// condiviso UI<->worker e' la "inbox" degli host (mutex + condvar) e il vettore
// dei risultati (passato per puntatore heap, ownership trasferita).

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <poll.h>
#include <netdb.h>
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
#endif

#include "watchdog.hpp"

#include <obs.h>
#include <obs-frontend-api.h>
#include <obs-data.h>
#include <util/config-file.h>
#include <util/base.h>

#include <QThread>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// =====================================================================
// Costanti (compile-time: non esposte nel dialog per tenere semplice la UI).
// =====================================================================
static const char *CONFIG_SECTION = "OBSWebRemote";

static constexpr int ANTI_FLAP_CONSECUTIVE    = 2;   // letture uguali per confermare
static constexpr int ANTI_LOOP_MAX_RESTARTS   = 3;   // N restart...
static constexpr int ANTI_LOOP_WINDOW_SEC     = 60;  // ...entro M secondi -> sospensione
static constexpr int ANTI_LOOP_REARM_CALM_SEC = 300; // host up stabile -> re-arm
static constexpr int PROBE_TIMEOUT_MS         = 1500; // timeout connect TCP

using clock_t_   = std::chrono::steady_clock;
using time_pt    = clock_t_::time_point;

// =====================================================================
// Tipi condivisi.
// =====================================================================
namespace {

struct HostPort {
	std::string host;
	int         port = 0;
};

// Mappatura sorgente->host costruita a ogni tick (solo thread UI).
struct Target {
	std::string source_name;
	std::string host;
	int         port = 0;
};

// Risultato di un probe (worker -> UI).
struct ProbeResult {
	std::string host;
	int         port = 0;
	bool        reachable = false;
};

// Stato anti-flap per host:porta (solo thread UI).
struct HostState {
	bool    confirmed_up = true; // ultimo stato CONFERMATO
	bool    initialized  = false;
	bool    pending_up   = true; // ultima lettura grezza in corso di conferma
	int     pending_run  = 0;    // quante letture grezze consecutive uguali
	time_pt up_since{};          // da quando l'host e' confermato up (per re-arm)
};

// Guardia anti-loop per-sorgente (solo thread UI).
struct SourceState {
	std::deque<time_pt> restarts; // timestamp dei restart recenti
	bool                suspended = false;
};

static std::string make_key(const std::string &host, int port)
{
	return host + ":" + std::to_string(port);
}

} // namespace

// =====================================================================
// Stato globale.
// =====================================================================
// --- Solo thread UI ---
static QTimer                                *g_timer = nullptr;
static int                                    g_interval_sec = 5;
static std::vector<Target>                    g_targets;        // mappatura corrente
static std::map<std::string, HostState>       g_host_state;     // key host:porta
static std::map<std::string, SourceState>     g_source_state;   // key nome sorgente

// --- Condivisi UI <-> worker ---
static std::atomic<bool>                      g_enabled{false};
static std::atomic<bool>                      g_running{false}; // worker vivo
static std::atomic<bool>                      g_round_in_flight{false};

static std::thread                            g_worker;
static std::mutex                             g_inbox_mu;
static std::condition_variable                g_inbox_cv;
static std::vector<HostPort>                  g_inbox;          // host da sondare
static bool                                   g_round_requested = false;
static bool                                   g_worker_stop     = false;

// =====================================================================
// Parsing URL: estrae (host, porta) solo per URL di rete "sondabili" via TCP.
// Ritorna false per percorsi locali (niente "://"), schemi non TCP
// (udp/rtp/srt/file...) e authority vuote. Cosi' la VLC source di musica con
// media locali NON viene mai toccata.
// =====================================================================
static bool parse_network_url(const char *value, HostPort &out)
{
	if (!value || !*value)
		return false;

	std::string v = value;
	auto        pos = v.find("://");
	if (pos == std::string::npos)
		return false; // percorso locale (C:\..., \\server\..., file senza schema)

	std::string scheme = v.substr(0, pos);
	for (auto &c : scheme)
		c = (char)tolower((unsigned char)c);

	int defport = 0;
	if (scheme == "rtsp")        defport = 554;
	else if (scheme == "rtsps")  defport = 322;
	else if (scheme == "http")   defport = 80;
	else if (scheme == "https")  defport = 443;
	else if (scheme == "rtmp")   defport = 1935;
	else if (scheme == "rtmps")  defport = 443;
	else return false; // file://, udp://, srt://, ... -> non sorvegliati

	std::string rest = v.substr(pos + 3);

	// Authority = tutto fino al primo '/'.
	auto        slash = rest.find('/');
	std::string authority = (slash == std::string::npos) ? rest : rest.substr(0, slash);

	// Rimuovi eventuale userinfo "user:pass@".
	auto at = authority.rfind('@');
	if (at != std::string::npos)
		authority = authority.substr(at + 1);
	if (authority.empty())
		return false;

	std::string host;
	int         port = defport;

	if (authority.front() == '[') {
		// IPv6 letterale: [::1]:554
		auto close = authority.find(']');
		if (close == std::string::npos)
			return false;
		host = authority.substr(1, close - 1);
		auto colon = authority.find(':', close);
		if (colon != std::string::npos)
			port = atoi(authority.c_str() + colon + 1);
	} else {
		auto colon = authority.rfind(':');
		if (colon != std::string::npos) {
			host = authority.substr(0, colon);
			port = atoi(authority.c_str() + colon + 1);
		} else {
			host = authority;
		}
	}

	if (host.empty() || port <= 0 || port > 65535)
		return false;

	out.host = std::move(host);
	out.port = port;
	return true;
}

// =====================================================================
// Probe TCP: connect non bloccante + select, timeout breve. Solo thread worker.
// =====================================================================
static bool tcp_probe(const std::string &host, int port, int timeout_ms)
{
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family   = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;

	struct addrinfo *res  = nullptr;
	std::string      pstr = std::to_string(port);
	if (getaddrinfo(host.c_str(), pstr.c_str(), &hints, &res) != 0 || !res)
		return false;

	bool ok = false;
	for (struct addrinfo *ai = res; ai && !ok; ai = ai->ai_next) {
#ifdef _WIN32
		SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (s == INVALID_SOCKET)
			continue;
		u_long nb = 1;
		ioctlsocket(s, FIONBIO, &nb);
		int r = connect(s, ai->ai_addr, (int)ai->ai_addrlen);
		bool wouldblock = (r == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK);
#else
		int s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (s < 0)
			continue;
		// Non ereditato dai processi figli di OBS (es. obs-ffmpeg-mux).
		fcntl(s, F_SETFD, FD_CLOEXEC);
		int flags = fcntl(s, F_GETFL, 0);
		fcntl(s, F_SETFL, flags | O_NONBLOCK);
		int  r = connect(s, ai->ai_addr, ai->ai_addrlen);
		bool wouldblock = (r < 0 && errno == EINPROGRESS);
#endif
		if (r == 0) {
			ok = true;
		} else if (wouldblock) {
#ifdef _WIN32
			fd_set wf, ef;
			FD_ZERO(&wf);
			FD_ZERO(&ef);
			FD_SET(s, &wf);
			FD_SET(s, &ef);
			struct timeval tv;
			tv.tv_sec  = timeout_ms / 1000;
			tv.tv_usec = (timeout_ms % 1000) * 1000;
			int  sel      = select(0, nullptr, &wf, &ef, &tv);
			bool writable = sel > 0 && FD_ISSET(s, &wf);
#else
			// poll e non select: fd_set va fuori dai limiti con
			// descrittori >= 1024, possibili dentro OBS.
			struct pollfd pfd = {s, POLLOUT, 0};
			bool writable = poll(&pfd, 1, timeout_ms) > 0;
#endif
			if (writable) {
				int       err = 0;
				socklen_t len = sizeof(err);
				if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len) == 0)
					ok = (err == 0);
			}
		}
#ifdef _WIN32
		closesocket(s);
#else
		close(s);
#endif
	}

	freeaddrinfo(res);
	return ok;
}

// =====================================================================
// Restart di una singola sorgente (thread UI): obs_source_update con le settings
// correnti rinnova la playlist VLC -> riapre il media. Equivale a togliere e
// rimettere la sorgente a mano.
// =====================================================================
static void restart_source(const std::string &name, const std::string &host)
{
	obs_source_t *src = obs_get_source_by_name(name.c_str());
	if (!src) {
		blog(LOG_WARNING,
		     "[web-remote] watchdog: sorgente '%s' non trovata per il restart",
		     name.c_str());
		return;
	}

	obs_data_t *settings = obs_source_get_settings(src);
	if (settings) {
		obs_source_update(src, settings);
		obs_data_release(settings);
	}
	obs_source_release(src);

	blog(LOG_INFO,
	     "[web-remote] watchdog: riavviata sorgente '%s' (host %s tornato raggiungibile)",
	     name.c_str(), host.c_str());
}

// Tenta il restart di una sorgente rispettando l'anti-loop. Ritorna senza fare
// nulla (e senza log spam) se la sorgente e' sospesa.
static void try_restart_with_antiloop(const std::string &name, const std::string &host)
{
	SourceState &ss = g_source_state[name];
	if (ss.suspended)
		return; // sospesa: lasciala com'e'

	const time_pt now = clock_t_::now();

	// Pota i restart fuori dalla finestra scorrevole.
	const auto window = std::chrono::seconds(ANTI_LOOP_WINDOW_SEC);
	while (!ss.restarts.empty() && (now - ss.restarts.front()) > window)
		ss.restarts.pop_front();

	if ((int)ss.restarts.size() >= ANTI_LOOP_MAX_RESTARTS) {
		ss.suspended = true;
		blog(LOG_WARNING,
		     "[web-remote] watchdog sospeso su '%s': troppi restart, "
		     "possibile problema persistente",
		     name.c_str());
		return;
	}

	ss.restarts.push_back(now);
	restart_source(name, host);
}

// =====================================================================
// Macchina a stati anti-flap + decisioni (thread UI), su consegna risultati.
// =====================================================================
static std::vector<std::string> sources_for_key(const std::string &key)
{
	std::vector<std::string> names;
	for (const auto &t : g_targets) {
		if (make_key(t.host, t.port) == key)
			names.push_back(t.source_name);
	}
	return names;
}

static void on_probe_results(void *param)
{
	std::vector<ProbeResult> *results =
		static_cast<std::vector<ProbeResult> *>(param);

	// Il round e' concluso: la UI puo' programmarne un altro.
	g_round_in_flight.store(false);

	if (!g_enabled.load() || !g_running.load()) {
		delete results;
		return;
	}

	const time_pt now = clock_t_::now();

	for (const ProbeResult &pr : *results) {
		const std::string key = make_key(pr.host, pr.port);
		HostState        &hs  = g_host_state[key];

		// Prima lettura: inizializza senza generare fronti.
		if (!hs.initialized) {
			hs.initialized  = true;
			hs.confirmed_up = pr.reachable;
			hs.pending_up   = pr.reachable;
			hs.pending_run  = ANTI_FLAP_CONSECUTIVE;
			if (pr.reachable)
				hs.up_since = now;
			continue;
		}

		// Conteggio letture grezze consecutive (anti-flap).
		if (pr.reachable == hs.pending_up) {
			hs.pending_run++;
		} else {
			hs.pending_up  = pr.reachable;
			hs.pending_run = 1;
		}

		const bool confirmable = hs.pending_run >= ANTI_FLAP_CONSECUTIVE;

		if (confirmable && pr.reachable != hs.confirmed_up) {
			// Cambio di stato CONFERMATO.
			hs.confirmed_up = pr.reachable;

			if (!pr.reachable) {
				// Fronte di discesa: caduta confermata. Log una volta.
				std::vector<std::string> names = sources_for_key(key);
				std::string list;
				for (size_t i = 0; i < names.size(); i++)
					list += (i ? ", " : "") + names[i];
				blog(LOG_WARNING,
				     "[web-remote] watchdog: host %s non raggiungibile "
				     "(sorgenti: %s)",
				     key.c_str(),
				     list.empty() ? "-" : list.c_str());
			} else {
				// Fronte di salita down->up: RESTART delle sorgenti.
				hs.up_since = now;
				for (const auto &name : sources_for_key(key))
					try_restart_with_antiloop(name, pr.host);
			}
		}

		// Re-arm anti-loop: host confermato up e stabile da abbastanza tempo
		// -> riabilita le sorgenti sospese su questo host.
		if (hs.confirmed_up) {
			if (hs.up_since.time_since_epoch().count() == 0)
				hs.up_since = now;
			const auto calm = std::chrono::seconds(ANTI_LOOP_REARM_CALM_SEC);
			if ((now - hs.up_since) >= calm) {
				for (const auto &name : sources_for_key(key)) {
					SourceState &ss = g_source_state[name];
					if (ss.suspended) {
						ss.suspended = false;
						ss.restarts.clear();
						blog(LOG_INFO,
						     "[web-remote] watchdog riabilitato su "
						     "'%s' (host stabile)",
						     name.c_str());
					}
				}
			}
		}
	}

	delete results;
}

// =====================================================================
// Thread worker: attende un round, sonda gli host, rimanda i risultati alla UI.
// =====================================================================
static void worker_main()
{
#ifdef _WIN32
	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);
#endif

	for (;;) {
		std::vector<HostPort> hosts;
		{
			std::unique_lock<std::mutex> lk(g_inbox_mu);
			g_inbox_cv.wait(lk, [] { return g_worker_stop || g_round_requested; });
			if (g_worker_stop)
				break;
			hosts = std::move(g_inbox);
			g_inbox.clear();
			g_round_requested = false;
		}

		auto *results = new std::vector<ProbeResult>();
		results->reserve(hosts.size());
		for (const HostPort &hp : hosts) {
			// Chiusura di OBS: non sondare gli host rimanenti.
			if (!g_running.load())
				break;
			ProbeResult pr;
			pr.host      = hp.host;
			pr.port      = hp.port;
			pr.reachable = tcp_probe(hp.host, hp.port, PROBE_TIMEOUT_MS);
			results->push_back(std::move(pr));
		}

		// Consegna alla UI (ownership del puntatore trasferita al task).
		obs_queue_task(OBS_TASK_UI, on_probe_results, results, false);
	}

#ifdef _WIN32
	WSACleanup();
#endif
}

// =====================================================================
// Enumerazione sorgenti + costruzione target (thread UI, dentro il tick).
// =====================================================================
static bool enum_source_cb(void *param, obs_source_t *src)
{
	auto *targets = static_cast<std::vector<Target> *>(param);

	const char *id = obs_source_get_unversioned_id(src);
	if (!id || strcmp(id, "vlc_source") != 0)
		return true; // non e' una VLC source

	const char *name = obs_source_get_name(src);
	if (!name)
		return true;

	// NB: il callback di obs_enum_sources riceve un riferimento PRESO IN
	// PRESTITO: non va rilasciato. Le settings invece vanno rilasciate.
	obs_data_t *settings = obs_source_get_settings(src);
	if (!settings)
		return true;

	obs_data_array_t *playlist = obs_data_get_array(settings, "playlist");
	if (playlist) {
		size_t n = obs_data_array_count(playlist);
		for (size_t i = 0; i < n; i++) {
			obs_data_t *item  = obs_data_array_item(playlist, i);
			const char *value = obs_data_get_string(item, "value");
			HostPort    hp;
			if (parse_network_url(value, hp))
				targets->push_back({name, hp.host, hp.port});
			obs_data_release(item);
		}
		obs_data_array_release(playlist);
	}

	obs_data_release(settings);
	return true;
}

static void on_tick()
{
	if (!g_enabled.load() || !g_running.load())
		return;

	// Salta il giro se il precedente non e' ancora rientrato: niente pile-up,
	// niente blocco della UI.
	if (g_round_in_flight.load())
		return;

	// Enumerazione e lettura settings: thread UI (sicuro per obs_source_*).
	g_targets.clear();
	obs_enum_sources(enum_source_cb, &g_targets);

	if (g_targets.empty())
		return;

	// Host unici da sondare.
	std::vector<HostPort> hosts;
	std::map<std::string, bool> seen;
	for (const auto &t : g_targets) {
		std::string key = make_key(t.host, t.port);
		if (seen.emplace(key, true).second)
			hosts.push_back({t.host, t.port});
	}

	g_round_in_flight.store(true);
	{
		std::lock_guard<std::mutex> lk(g_inbox_mu);
		g_inbox           = std::move(hosts);
		g_round_requested = true;
	}
	g_inbox_cv.notify_one();
}

// =====================================================================
// Gestione timer / abilitazione (thread UI).
// =====================================================================
static void apply_enabled(bool enabled, int interval_sec)
{
	g_interval_sec = interval_sec > 0 ? interval_sec : 5;
	g_enabled.store(enabled);

	if (enabled) {
		if (!g_timer) {
			g_timer = new QTimer();
			QObject::connect(g_timer, &QTimer::timeout, g_timer,
					 [] { on_tick(); });
		}
		g_timer->setInterval(g_interval_sec * 1000);
		g_timer->start();
		blog(LOG_INFO, "[web-remote] watchdog attivo (intervallo %ds)",
		     g_interval_sec);
	} else {
		if (g_timer)
			g_timer->stop();
		// Reset stato: una riabilitazione riparte pulita.
		g_targets.clear();
		g_host_state.clear();
		g_source_state.clear();
		g_round_in_flight.store(false);
		blog(LOG_INFO, "[web-remote] watchdog disattivato");
	}
}

// =====================================================================
// API pubblica.
// =====================================================================
void watchdog_start(bool enabled, int interval_sec)
{
	if (g_running.load())
		return; // gia' avviato

	g_running.store(true);
	{
		std::lock_guard<std::mutex> lk(g_inbox_mu);
		g_worker_stop     = false;
		g_round_requested = false;
	}
	g_worker = std::thread(worker_main);

	apply_enabled(enabled, interval_sec);
}

void watchdog_reconfigure(bool enabled, int interval_sec)
{
	// Reset completo dello stato e riapplicazione.
	g_host_state.clear();
	g_source_state.clear();
	apply_enabled(enabled, interval_sec);
}

void watchdog_set_enabled(bool enabled)
{
	// Persisti il flag cosi' sopravvive al riavvio di OBS.
	config_t *cfg = obs_frontend_get_user_config();
	if (cfg) {
		config_set_bool(cfg, CONFIG_SECTION, "WatchdogEnabled", enabled);
		config_save(cfg);
	}
	apply_enabled(enabled, g_interval_sec);
}

void watchdog_stop()
{
	g_running.store(false);
	g_enabled.store(false);

	// Ferma il worker e join (sicuro da qualunque thread).
	if (g_worker.joinable()) {
		{
			std::lock_guard<std::mutex> lk(g_inbox_mu);
			g_worker_stop = true;
		}
		g_inbox_cv.notify_one();
		g_worker.join();
	}

	// Il QTimer ha affinita' col thread UI: toccalo solo se siamo li'. In
	// fase di chiusura di OBS l'unload puo' arrivare da un altro thread con la
	// UI gia' smontata; in quel caso si lascia stare (il processo termina).
	if (g_timer && g_timer->thread() == QThread::currentThread()) {
		g_timer->stop();
		delete g_timer;
		g_timer = nullptr;
	}
}

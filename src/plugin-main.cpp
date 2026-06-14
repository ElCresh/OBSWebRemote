// plugin-main.cpp
// Plugin OBS che espone /<token>/start e /<token>/stop via HTTP,
// con porta e token configurabili da Tools -> HTTP Control Settings.
//
// Dipendenze:
//   - libobs / obs-frontend-api (GPLv2+)
//   - cpp-httplib (httplib.h, MIT)
//   - Qt6 Widgets (dialog di configurazione)
//
// Linka OBS (GPLv2+), quindi va distribuito sotto GPLv2+.

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>

#include "httplib.h"
#include "commands.hpp"
#include "settings-dialog.hpp"
#include "watchdog.hpp"

#include <QAction>
#include <QMainWindow>
#include <QWidget>

#include <cstdint>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-web-remote", "en-US")

static const char *BIND_ADDR      = "0.0.0.0";
static const char *CONFIG_SECTION = "OBSWebRemote";
static const int   DEFAULT_PORT   = 5002;

static const bool  DEFAULT_WD_ENABLED  = true;
static const int   DEFAULT_WD_INTERVAL = 5;

static std::mutex                       g_mu;
static std::unique_ptr<httplib::Server> g_svr;
static std::thread                      g_svr_thread;
static int                              g_port  = DEFAULT_PORT;
static std::string                      g_token;
static std::string                      g_web_password;

static std::string generate_token_hex()
{
	static const char hex[] = "0123456789abcdef";
	std::random_device                  rd;
	std::mt19937_64                     gen((static_cast<uint64_t>(rd()) << 32) ^ rd());
	std::uniform_int_distribution<int>  dist(0, 15);
	std::string out;
	out.reserve(32);
	for (int i = 0; i < 32; ++i)
		out.push_back(hex[dist(gen)]);
	return out;
}

// Chiamanti: tengono g_mu.
static void stop_server_locked()
{
	if (g_svr)
		g_svr->stop();
	if (g_svr_thread.joinable())
		g_svr_thread.join();
	g_svr.reset();
}

static void start_server_locked(int port, std::string token,
				std::string web_password)
{
	g_port         = port;
	g_token        = std::move(token);
	g_web_password = std::move(web_password);

	g_svr = std::make_unique<httplib::Server>();

	// Tutte le rotte sono registrate dal modulo commands. Token e password
	// passati per valore: riflettono eventuali cambi da dialog.
	register_http_commands(*g_svr, g_token, g_web_password);

	const int p = g_port;
	g_svr_thread = std::thread([p] { g_svr->listen(BIND_ADDR, p); });

	blog(LOG_INFO, "[web-remote] server riavviato su %s:%d (token len=%zu)",
	     BIND_ADDR, p, g_token.size());
}

static void restart_server(int new_port, std::string new_token,
			   std::string new_web_password)
{
	std::lock_guard<std::mutex> lk(g_mu);
	stop_server_locked();
	start_server_locked(new_port, std::move(new_token),
			    std::move(new_web_password));
}

static void persist_config(int port, const std::string &token,
			   const std::string &web_password)
{
	config_t *cfg = obs_frontend_get_user_config();
	if (!cfg)
		return;
	config_set_int(cfg, CONFIG_SECTION, "Port", port);
	config_set_string(cfg, CONFIG_SECTION, "Token", token.c_str());
	config_set_string(cfg, CONFIG_SECTION, "WebUiPassword",
			  web_password.c_str());
	config_save(cfg);
}

static void persist_watchdog(bool enabled, int interval_sec)
{
	config_t *cfg = obs_frontend_get_user_config();
	if (!cfg)
		return;
	config_set_bool(cfg, CONFIG_SECTION, "WatchdogEnabled", enabled);
	config_set_int(cfg, CONFIG_SECTION, "WatchdogIntervalSec", interval_sec);
	config_save(cfg);
}

static bool watchdog_enabled_from_config()
{
	config_t *cfg = obs_frontend_get_user_config();
	if (!cfg)
		return DEFAULT_WD_ENABLED;
	return config_get_bool(cfg, CONFIG_SECTION, "WatchdogEnabled");
}

static int watchdog_interval_from_config()
{
	config_t *cfg = obs_frontend_get_user_config();
	if (!cfg)
		return DEFAULT_WD_INTERVAL;
	int v = (int)config_get_int(cfg, CONFIG_SECTION, "WatchdogIntervalSec");
	return v > 0 ? v : DEFAULT_WD_INTERVAL;
}

static std::string web_ui_password_from_config()
{
	config_t *cfg = obs_frontend_get_user_config();
	if (!cfg)
		return "";
	const char *v = config_get_string(cfg, CONFIG_SECTION, "WebUiPassword");
	return v ? v : "";
}

static void open_settings_dialog()
{
	int         curPort;
	std::string curToken;
	{
		std::lock_guard<std::mutex> lk(g_mu);
		curPort  = g_port;
		curToken = g_token;
	}

	bool curWdEnabled  = watchdog_enabled_from_config();
	int  curWdInterval = watchdog_interval_from_config();
	std::string curWebPassword = web_ui_password_from_config();

	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	WebRemoteSettingsDialog dlg(curPort, QString::fromStdString(curToken),
				    curWdEnabled, curWdInterval,
				    QString::fromStdString(curWebPassword), main);
	if (dlg.exec() != QDialog::Accepted)
		return;

	int         newPort  = dlg.port();
	std::string newToken = dlg.token().toStdString();
	if (newToken.empty())
		newToken = generate_token_hex();
	std::string newWebPassword = dlg.webPassword().toStdString();

	persist_config(newPort, newToken, newWebPassword);
	restart_server(newPort, newToken, newWebPassword);

	// Watchdog: applica a caldo (effetto immediato, niente riavvio di OBS).
	bool newWdEnabled  = dlg.watchdogEnabled();
	int  newWdInterval = dlg.watchdogInterval();
	persist_watchdog(newWdEnabled, newWdInterval);
	watchdog_reconfigure(newWdEnabled, newWdInterval);
}

static void on_frontend_event(enum obs_frontend_event ev, void *)
{
	// Inoltra ogni evento al modulo commands (tracking durate stream/record).
	commands_on_frontend_event((int)ev);

	if (ev != OBS_FRONTEND_EVENT_FINISHED_LOADING)
		return;

	// OBS pronto: avvia il watchdog IP-camera (timer + worker). Gira sul
	// thread UI, come questo callback.
	watchdog_start(watchdog_enabled_from_config(), watchdog_interval_from_config());

	QAction *action = static_cast<QAction *>(
		obs_frontend_add_tools_menu_qaction(obs_module_text("WebRemote.Menu")));
	if (!action)
		return;

	QObject::connect(action, &QAction::triggered, action,
			 []() { open_settings_dialog(); });
}

bool obs_module_load(void)
{
	config_t *cfg = obs_frontend_get_user_config();

	int         port = DEFAULT_PORT;
	std::string token;

	if (cfg) {
		config_set_default_int(cfg, CONFIG_SECTION, "Port", DEFAULT_PORT);
		config_set_default_string(cfg, CONFIG_SECTION, "Token", "");
		config_set_default_string(cfg, CONFIG_SECTION, "WebUiPassword", "");
		config_set_default_string(cfg, CONFIG_SECTION, "SceneSwitchMode", "auto");
		config_set_default_bool(cfg, CONFIG_SECTION, "WatchdogEnabled",
					DEFAULT_WD_ENABLED);
		config_set_default_int(cfg, CONFIG_SECTION, "WatchdogIntervalSec",
				       DEFAULT_WD_INTERVAL);

		port = (int)config_get_int(cfg, CONFIG_SECTION, "Port");
		const char *t = config_get_string(cfg, CONFIG_SECTION, "Token");
		if (t)
			token = t;
	}

	if (token.empty()) {
		token = generate_token_hex();
		if (cfg) {
			config_set_string(cfg, CONFIG_SECTION, "Token", token.c_str());
			config_save(cfg);
		}
	}

	std::string web_password;
	if (cfg) {
		const char *wp =
			config_get_string(cfg, CONFIG_SECTION, "WebUiPassword");
		if (wp)
			web_password = wp;
	}

	{
		std::lock_guard<std::mutex> lk(g_mu);
		start_server_locked(port, std::move(token),
				    std::move(web_password));
	}

	obs_frontend_add_event_callback(on_frontend_event, nullptr);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);
	watchdog_stop();
	std::lock_guard<std::mutex> lk(g_mu);
	stop_server_locked();
	blog(LOG_INFO, "[web-remote] arrestato");
}

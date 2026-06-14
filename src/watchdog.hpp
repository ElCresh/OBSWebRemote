// watchdog.hpp
// Watchdog per IP camera servite da VLC source di rete (RTSP, ecc.).
//
// OBS, su una VLC source, NON riconnette da solo allo stream RTSP dopo che la
// camera si spegne/riaccende, e lo stato interno della sorgente non e'
// affidabile per rilevarlo. Questo modulo rileva la caduta dell'host via PROBE
// TCP (non leggendo lo stato OBS) e, sul fronte di salita down->up, riavvia
// programmaticamente la sorgente (obs_source_update), equivalente al "togli e
// rimetti la sorgente" manuale.
//
// Design completo: docs/superpowers/specs/2026-06-07-vlc-watchdog-design.md
//
// Tutte le funzioni vanno chiamate sul thread UI di OBS (gli handler HTTP
// passano da obs_queue_task(OBS_TASK_UI, ...)). Il probing di rete avviene su un
// thread worker dedicato: la UI non si blocca mai sull'I/O.

#pragma once

// Avvia il watchdog (thread worker + QTimer). Chiamare a OBS pronto
// (OBS_FRONTEND_EVENT_FINISHED_LOADING). enabled/interval_sec dalla config.
void watchdog_start(bool enabled, int interval_sec);

// Riapplica enabled/intervallo a caldo (dopo il dialog Settings). Resetta lo
// stato (host e anti-loop): un eventuale riavvio riparte pulito.
void watchdog_reconfigure(bool enabled, int interval_sec);

// Kill-switch a runtime (endpoint HTTP /watchdog/on|off). Applica subito e
// persiste WatchdogEnabled in config. Mantiene l'intervallo corrente.
void watchdog_set_enabled(bool enabled);

// Ferma timer e worker (join). Chiamare da obs_module_unload.
void watchdog_stop();

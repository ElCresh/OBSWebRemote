// commands.hpp
// Comandi HTTP del plugin obs-http-control: dispatch, auth e handler.
//
// Tutta la logica delle rotte vive qui; plugin-main.cpp resta responsabile
// del ciclo di vita del server, della config e del token.

#pragma once

#include "httplib.h"

#include <string>

// Registra tutte le rotte (start/stop, record, status, scenes, scene) sul
// server passato. Il token viene catturato per valore: va richiamata a ogni
// (ri)avvio del server, cosi' riflette eventuali cambi da dialog.
void register_http_commands(httplib::Server &svr, std::string token,
			    std::string web_password);

// Inoltro degli eventi frontend di OBS (chiamato dal callback in plugin-main,
// quindi sul thread UI). Serve a tracciare i timestamp di start/stop per
// calcolare le durate riportate da /status. Il parametro e' un
// enum obs_frontend_event passato come int per non esporre header OBS qui.
void commands_on_frontend_event(int ev);

// ui-task.hpp
// Esecuzione sincrona sul thread UI di OBS, ma ANNULLABILE.
//
// Perche' non obs_queue_task(OBS_TASK_UI, ..., wait=true): in chiusura (o al
// riavvio del server dal dialog) il thread UI fa join sui thread HTTP; se uno di
// questi sta a sua volta aspettando la UI, OBS resta bloccato per sempre. Qui chi
// aspetta puo' essere sbloccato con ui_tasks_cancel() prima del join.

#pragma once

#include <functional>

// Esegue fn sul thread UI e attende. Ritorna false se annullata: in quel caso fn
// non e' stata eseguita, o il suo risultato va ignorato. fn puo' girare dopo il
// ritorno del chiamante: deve possedere i propri dati (shared_ptr, per valore).
bool ui_task_run_sync(std::function<void()> fn);

// Accoda fn sul thread UI senza attendere. Scartata se nel frattempo il server
// e' stato fermato.
void ui_task_post(std::function<void()> fn);

// Riapre la coda (prima di avviare il server) / annulla tutto cio' che e' in
// attesa e rifiuta i nuovi task (prima di fermarlo).
void ui_tasks_enable();
void ui_tasks_cancel();

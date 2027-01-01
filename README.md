# OBS WebRemote

Plugin per OBS Studio che espone un piccolo server HTTP per controllare OBS da
remoto (pensato per Home Assistant): start/stop streaming, recording e replay
buffer, lettura dello stato, metriche del PC (CPU/GPU/RAM), lista/cambio scene.
Porta, token ed eventuale password della web UI sono configurabili da
**Tools → OBS WebRemote Settings**.

## Installazione

Richiede **OBS Studio 33 o successivo** (con OBS 32 e precedenti usa la 0.11.1).

### Windows

Scompatta lo zip in `C:\ProgramData\obs-studio\plugins\`, ottenendo la
struttura introdotta da OBS 33:

```
obs-web-remote\obs-web-remote.dll
obs-web-remote\data\...
```

Se aggiorni da una versione precedente, chiudi OBS e cancella la vecchia cartella
`obs-web-remote\bin`: OBS 33 la considera "Legacy" e non serve più. Porta, token e
altre impostazioni restano invariati.

### Linux

OBS 33 non supporta più Ubuntu 24.04: il `.deb` ufficiale è solo per la 26.04 e il
PPA per la 24.04 si ferma a OBS 32. Su **Ubuntu 24.04** serve quindi OBS da
**Flatpak**; su Ubuntu 26.04 va bene anche il `.deb`/PPA.

| OBS | Pacchetto | Cartella dei plugin |
|-----|-----------|---------------------|
| Flatpak (Ubuntu 24.04) | `...-linux-flatpak-x86_64.tar.gz` | `~/.var/app/com.obsproject.Studio/data/obs-studio/plugins/` |
| `.deb`/PPA (Ubuntu 26.04) | `...-linux-native-x86_64.tar.gz` | `~/.local/share/obs-studio/plugins/` |

I due pacchetti non sono intercambiabili: ognuno è compilato con le librerie del
proprio OBS.

Installazione su Ubuntu 24.04:

```bash
sudo apt install flatpak
flatpak remote-add --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install flathub com.obsproject.Studio

# a OBS chiuso
P=~/.var/app/com.obsproject.Studio/data/obs-studio/plugins
mkdir -p "$P"
tar -xzf obs-web-remote-*-linux-flatpak-x86_64.tar.gz -C "$P"
flatpak run com.obsproject.Studio
```

Al primo avvio il plugin genera un token nuovo. Per non toccare Home Assistant,
apri **Tools → OBS WebRemote Settings** e incolla il token usato su Windows. Se il
firewall è attivo, apri la porta solo per Home Assistant:

```bash
sudo ufw allow from <IP-di-Home-Assistant> to any port 5002 proto tcp
```

L'uso della GPU in `/system` è disponibile con schede AMD e NVIDIA; con le Intel
`gpu_available` è `false`.

## Compilazione

Stesso codice e stesso `CMakeLists.txt` su tutti i sistemi.

**Windows** (Visual Studio 2026): le dipendenze vengono scaricate da CMake.

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64
powershell -ExecutionPolicy Bypass -File .\pack.ps1
```

**Linux, per OBS Flatpak**: si compila dentro il sandbox di OBS, non servono altri
pacchetti di sviluppo.

```bash
flatpak install flathub "$(flatpak info --show-sdk com.obsproject.Studio)"
./build-linux.sh flatpak
```

**Linux, per OBS da `.deb`/PPA** (Ubuntu 26.04):

```bash
sudo apt install build-essential cmake ninja-build pkg-config \
  libgles2-mesa-dev libsimde-dev qt6-base-dev qt6-base-private-dev
./build-linux.sh native
```

Il pacchetto pronto finisce in `dist/linux-flatpak/` o `dist/linux-native/`.

## Autenticazione

I **comandi che cambiano stato** (start/stop, record/*, replay/*, scene setter)
richiedono il token. Gli **endpoint di lettura** (`GET /status`, `/scenes`,
`/system`) sono invece **aperti senza token** sulla LAN, così dashboard e
integrazione HA possono consumarli — vedi [Dashboard](#dashboard).

Opzionale: in **Tools → OBS WebRemote Settings** puoi impostare una **password
della web UI** (HTTP Basic auth). Protegge solo le pagine HTML (`GET /`,
`/help.html`); le API JSON restano aperte, così l'integrazione HA non richiede
credenziali.

Per i comandi protetti, due canali equivalenti:

| Metodo | Come | Note |
|--------|------|------|
| **Header `X-Auth-Token`** (preferito) | `-H "X-Auth-Token: <token>"`, path senza token (es. `/start`) | Consigliato: il token non finisce negli URL/log dei proxy. |
| Token nel path (legacy) | `/<token>/start` | Retrocompatibile con le automazioni esistenti. |

Su un comando protetto, token mancante o errato (da entrambi i canali) →
**403 Forbidden**. Il token non viene mai scritto nei log.

## Endpoint

Base URL: `http://<host>:<porta>` (porta di default **5002**). Negli esempi
`{T}` è il token e `HOST` l'IP dello streamer.

| Metodo | Path | Descrizione |
|--------|------|-------------|
| GET  | `/` | Dashboard di stato (HTML, sola lettura, **senza token**) |
| GET  | `/help.html` | Pagina di help dei comandi (HTML, **senza token**) |
| GET  | `/help` | Elenco comandi in JSON, auto-generato (**senza token**) |
| POST | `/<T>/start` · `/start` | Avvia lo streaming (no-op se già attivo) |
| POST | `/<T>/stop` · `/stop` | Ferma lo streaming |
| POST | `/<T>/record/start` · `/record/start` | Avvia la registrazione |
| POST | `/<T>/record/stop` · `/record/stop` | Ferma la registrazione |
| POST | `/<T>/watchdog/on` · `/watchdog/on` | Abilita il watchdog IP-camera (a caldo) |
| POST | `/<T>/watchdog/off` · `/watchdog/off` | Disabilita il watchdog IP-camera (a caldo) |
| POST | `/<T>/replay/start` · `/replay/start` | Avvia il replay buffer |
| POST | `/<T>/replay/stop` · `/replay/stop` | Ferma il replay buffer |
| POST | `/<T>/replay/save` · `/replay/save` | Salva la clip del replay buffer |
| GET  | `/<T>/auth/check` · `/auth/check` | Verifica il token: 200 se valido, 403 altrimenti |
| GET  | `/<T>/status` · `/status` | Stato corrente in JSON (include `version` del plugin) |
| GET  | `/<T>/scenes` · `/scenes` | Lista scene + scena corrente in JSON |
| GET  | `/<T>/system` · `/system` | Uso CPU/GPU/RAM del PC in JSON |
| POST | `/<T>/scene?name=<scena>` · `/scene?name=...` | Cambia scena (studio-mode aware) |

I comandi che cambiano stato rispondono `OK` (text/plain); i comandi di lettura
rispondono `application/json`.

Comandi ripetuti: uno `/start` mentre la diretta si sta già connettendo e un
`/record/stop` mentre la registrazione si sta già chiudendo rispondono `OK` ma non
fanno nulla. Uno `/stop` inviato **mentre la diretta si sta ancora connettendo** non
la annulla: va ripetuto quando `/status` riporta `"streaming": true`.

> Questa tabella ha una controparte sempre allineata: `GET /help` (JSON) e la
> pagina `GET /help.html` sono **auto-generate dalla dispatch table** del plugin.
> Aggiungendo una rotta nel codice, l'help si aggiorna da solo — vedi
> [Dashboard](#dashboard) per la stessa filosofia.

### `GET /status`

```json
{
  "streaming": true,
  "recording": false,
  "replay_buffer_active": false,
  "studio_mode": false,
  "current_scene": "Live",
  "stream_duration_sec": 312,
  "record_duration_sec": 0
}
```

Le durate sono in secondi, calcolate dai timestamp degli eventi di start/stop di
OBS (0 quando l'output non è attivo).

### `GET /scenes`

```json
{
  "scenes": [{ "name": "Intro" }, { "name": "Live" }, { "name": "Outro" }],
  "current_scene": "Live"
}
```

### `POST /scene`

Il nome scena va passato come query param **URL-encoded** (`name`), non nel path
(può contenere spazi/accenti). Comportamento in base allo studio mode:

* studio mode **OFF** → cambia direttamente la scena di program.
* studio mode **ON**, `mode=auto` (default) → imposta la preview e **transiziona** in program.
* studio mode **ON**, `mode=preview_only` → imposta solo la preview.

La modalità si può forzare per-richiesta con `?mode=auto|preview_only`; altrimenti
si usa la chiave di config `[HttpControl] SceneSwitchMode` (default `auto`).

## Dashboard

Apri **`http://HOST:5002/`** nel browser per una dashboard di stato di sola
lettura, servita dal plugin stesso. Fa polling di `/status` e `/scenes` ogni 2
secondi e mostra:

* badge ON/OFF per streaming, recording, replay buffer e studio mode;
* la durata di streaming/recording (formattata `h:mm:ss`), visibile solo quando
  l'output è attivo;
* la scena corrente in evidenza e l'elenco delle scene, con quella attiva
  evidenziata.

Se OBS si chiude o la rete cade, la pagina mostra «non raggiungibile» e riprende
da sola al tick successivo.

> **Sola lettura, senza auth.** La dashboard e i tre endpoint di lettura
> (`/`, `/status`, `/scenes`) sono accessibili **senza token**: pensata per la LAN.
> I comandi (start/stop, record, cambio scena) restano protetti dal token. Non ci
> sono pulsanti d'azione in questa versione: è un display puro.

La pagina è un singolo file statico, **`data/dashboard.html`** (HTML+CSS+JS inline,
nessuna dipendenza esterna). Viene letta a ogni richiesta: per cambiarne l'aspetto
basta modificare quel file e ricaricare il browser — **niente ricompilazione né
riavvio di OBS**.

## Watchdog IP-camera

Su una **VLC source** che punta a uno stream di rete (es. `rtsp://…` di una IP
camera), OBS **non riconnette da solo** dopo che la camera si spegne e si
riaccende: lo stream resta nero finché non si **toglie e rimette la sorgente** a
mano. Il watchdog automatizza esattamente quel gesto.

**Come funziona**

* **Auto-discovery.** A intervalli regolari (default **5 s**) enumera da solo le
  VLC source. Nessuna lista di IP o di sorgenti da configurare.
* **Filtro per URL.** Per ogni VLC source legge gli URL della playlist:
  * URL di rete con host (`rtsp://`, `rtsps://`, `http(s)://`, `rtmp(s)://`) →
    **sorvegliato**;
  * percorso a file locale (`C:\…\musica.mp3`, `file://…`, senza host di rete) →
    **ignorato**. Una VLC source di **musica con media locali non viene mai
    toccata**.
* **Rilevamento via rete, non via stato OBS.** L'host estratto dall'URL viene
  sondato con un **connect TCP** sulla porta dello stream (RTSP: 554 di default,
  o la porta esplicita nell'URL). Il probing gira su un thread separato: la UI di
  OBS non si blocca mai.
* **Restart solo sul fronte di salita.** La sorgente viene riavviata **solo**
  quando il suo host passa da *non raggiungibile* a *raggiungibile* (la camera è
  tornata su). Una camera sempre online non viene toccata; una camera ancora giù
  non viene riavviata in loop.
* **Anti-flap.** Un cambio di stato è valido solo dopo **2** letture consecutive
  concordi: un singolo ping perso non scatena nulla.
* **Guardia anti-loop (per-sorgente).** Se la *stessa* sorgente viene riavviata
  più di **3 volte in 60 s**, il watchdog si **sospende su quella sola
  sorgente** (le altre camere restano sorvegliate) e logga una volta
  `watchdog sospeso su <source>: troppi restart`. Si riabilita da sola quando
  l'host resta stabilmente raggiungibile per qualche minuto, oppure al riavvio di
  OBS / dopo un cambio nelle impostazioni.

**Log** (in `Help → Log Files`): una riga quando un host risulta giù, una quando
una sorgente viene riavviata, una quando una sorgente viene sospesa. Nessuno spam
per-tick.

**Configurazione.** In **Tools → OBS WebRemote Settings**:

* **Enable camera watchdog** (default **on**) — interruttore generale, con
  effetto **immediato** (non serve riavviare OBS).
* **Watchdog interval** (default **5 s**) — ogni quanto sondare gli host.

Si può accendere/spegnere anche da remoto (es. Home Assistant) con
`POST /watchdog/on` e `POST /watchdog/off` (protetti da token).

> **Fuori scope:** il watchdog tocca **solo** VLC source di rete cadute. Non
> interferisce con streaming, recording o cambio scena, e non agisce su Media
> Source o altri tipi di sorgente.

## Esempi `curl`

```bash
# Streaming (header auth, preferito)
curl -X POST -H "X-Auth-Token: {T}" http://HOST:5002/start
curl -X POST -H "X-Auth-Token: {T}" http://HOST:5002/stop

# Recording
curl -X POST -H "X-Auth-Token: {T}" http://HOST:5002/record/start
curl -X POST -H "X-Auth-Token: {T}" http://HOST:5002/record/stop

# Watchdog IP-camera (accendi/spegni a caldo)
curl -X POST -H "X-Auth-Token: {T}" http://HOST:5002/watchdog/on
curl -X POST -H "X-Auth-Token: {T}" http://HOST:5002/watchdog/off

# Stato e scene (lettura: APERTI, nessun token necessario)
curl http://HOST:5002/status
curl http://HOST:5002/scenes
curl http://HOST:5002/help         # elenco comandi in JSON (auto-generato)
curl http://HOST:5002/             # dashboard HTML

# Cambio scena (nome URL-encoded)
curl -X POST -H "X-Auth-Token: {T}" "http://HOST:5002/scene?name=Scena%20Live"
curl -X POST -H "X-Auth-Token: {T}" "http://HOST:5002/scene?name=Intro&mode=preview_only"

# Forma legacy: token nel path (sempre supportata)
curl -X POST "http://HOST:5002/{T}/start"

# Comando senza/errato token -> 403 (i comandi restano protetti)
curl -i -X POST http://HOST:5002/start
curl -i -X POST -H "X-Auth-Token: nope" http://HOST:5002/start
```

## Home Assistant (custom integration)

A native Home Assistant integration lives in `custom_components/obs_web_remote/`.

**Install (HACS):** add this repo as a custom repository (type *Integration*),
install **OBS WebRemote**, restart HA. **Manuale:** copia
`custom_components/obs_web_remote/` nella config di HA
(`config/custom_components/`) e riavvia.

**Setup:** Settings → Devices & Services → Add Integration → *OBS WebRemote*.
Inserisci host (es. `10.0.0.40`), porta (`5002`) e il token. L'intervallo di
polling si regola dopo da *Configure* dell'integrazione (default 10 s).

**Entità** (raggruppate sotto un unico device): `switch` streaming/registrazione/replay
buffer, `button` salva replay, `select` scena, `binary_sensor` studio mode, e
`sensor` per le durate streaming/registrazione più CPU/GPU/RAM dell'intero PC
(via l'endpoint `/system`). La versione del plugin è mostrata come `sw_version`
del device.

**Compatibilità.** L'integrazione richiede un plugin ≥ 0.10.0: una versione più
vecchia viene rifiutata al setup e segnalata a runtime (repair issue). Il
controllo legge il campo `version` da `/status`.

> Test della integration: HA non gira su Windows nativo (`fcntl`); la suite
> `tests/ha/` va eseguita su Linux (WSL/Docker — vedi il piano in
> `docs/superpowers/plans/`).

### Legacy: `rest_command` (ancora valido)

Lo schema "spara comandi + un `rest` sensor su `/status`" resta valido per
automazioni preesistenti col token nel path, ma l'integrazione qui sopra è la
via consigliata.

```yaml
# configuration.yaml
rest_command:
  obs_start_stream:
    url: "http://10.0.0.40:5002/start"
    method: POST
    headers:
      X-Auth-Token: !secret obs_http_token
```

> Metti il token in `secrets.yaml` (`obs_http_token: <token>`).

---

# OBS Plugin Template

Questo progetto è basato su [obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate);
la documentazione di build/CI originale del template è riportata qui sotto.

## Introduction

The plugin template is meant to be used as a starting point for OBS Studio plugin development. It includes:

* Boilerplate plugin source code
* A CMake project file
* GitHub Actions workflows and repository actions

## Supported Build Environments

| Platform  | Tool   |
|-----------|--------|
| Windows   | Visual Studio 18 2026 |
| macOS     | XCode 26.5 |
| Windows, macOS  | CMake 3.30.5 |
| Ubuntu 26.04 | CMake 3.28.3 |
| Ubuntu 26.04 | `ninja-build` |
| Ubuntu 26.04 | `pkg-config`
| Ubuntu 26.04 | `build-essential` |

## Quick Start

An absolute bare-bones [Quick Start Guide](https://github.com/obsproject/obs-plugintemplate/wiki/Quick-Start-Guide) is available in the wiki.

## Documentation

All documentation can be found in the [Plugin Template Wiki](https://github.com/obsproject/obs-plugintemplate/wiki).

Suggested reading to get up and running:

* [Getting started](https://github.com/obsproject/obs-plugintemplate/wiki/Getting-Started)
* [Build system requirements](https://github.com/obsproject/obs-plugintemplate/wiki/Build-System-Requirements)
* [Build system options](https://github.com/obsproject/obs-plugintemplate/wiki/CMake-Build-System-Options)

## GitHub Actions & CI

Default GitHub Actions workflows are available for the following repository actions:

* `push`: Run for commits or tags pushed to `master` or `main` branches.
* `pr-pull`: Run when a Pull Request has been pushed or synchronized.
* `dispatch`: Run when triggered by the workflow dispatch in GitHub's user interface.
* `build-project`: Builds the actual project and is triggered by other workflows.
* `check-format`: Checks CMake and plugin source code formatting and is triggered by other workflows.

The workflows make use of GitHub repository actions (contained in `.github/actions`) and build scripts (contained in `.github/scripts`) which are not needed for local development, but might need to be adjusted if additional/different steps are required to build the plugin.

### Retrieving build artifacts

Successful builds on GitHub Actions will produce build artifacts that can be downloaded for testing. These artifacts are commonly simple archives and will not contain package installers or installation programs.

### Building a Release

To create a release, an appropriately named tag needs to be pushed to the `main`/`master` branch using semantic versioning (e.g., `12.3.4`, `23.4.5-beta2`). A draft release will be created on the associated repository with generated installer packages or installation programs attached as release artifacts.

## Signing and Notarizing on macOS

Basic concepts of codesigning and notarization on macOS are explained in the correspodning [Wiki article](https://github.com/obsproject/obs-plugintemplate/wiki/Codesigning-On-macOS) which has a specific section for the [GitHub Actions setup](https://github.com/obsproject/obs-plugintemplate/wiki/Codesigning-On-macOS#setting-up-code-signing-for-github-actions).

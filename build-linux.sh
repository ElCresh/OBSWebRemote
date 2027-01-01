#!/usr/bin/env bash
# Compila obs-web-remote per Linux e prepara la cartella pronta da installare.
#
#   ./build-linux.sh flatpak   OBS 33 da Flathub (l'unica via su Ubuntu 24.04)
#   ./build-linux.sh native    OBS 33 installato dal .deb/PPA (Ubuntu 26.04)
#
# Risultato: dist/linux-<modo>/obs-web-remote/ e il relativo .tar.gz
set -euo pipefail

mode="${1:-}"
app=com.obsproject.Studio
name=obs-web-remote
cd "$(dirname "$(readlink -f "$0")")"
root="$PWD"
build="build_linux_$mode"

# Uguale nei due modi; in flatpak gira dentro il sandbox, con l'SDK e l'OBS reali.
compile='
  cmake --preset ubuntu-x86_64 -B "$1" -DCMAKE_COMPILE_WARNING_AS_ERROR=ON "${@:2}"
  cmake --build "$1" --parallel
'

case "$mode" in
  flatpak)
    flatpak info "$app" >/dev/null || { echo "Manca OBS: flatpak install flathub $app" >&2; exit 1; }
    sdk="$(flatpak info --show-sdk "$app")"
    flatpak info "$sdk" >/dev/null || { echo "Manca l'SDK: flatpak install flathub $sdk" >&2; exit 1; }
    flatpak run --devel --filesystem="$root" --cwd="$root" --command=bash "$app" \
      -euo pipefail -c "$compile" _ "$build" -DCMAKE_PREFIX_PATH=/app
    ;;
  native)
    bash -euo pipefail -c "$compile" _ "$build"
    ;;
  *)
    sed -n '2,7s/^# \{0,1\}//p' "$0" >&2
    exit 2
    ;;
esac

# Struttura attesa da OBS 33: .so nella radice del plugin, accanto a data/.
out="dist/linux-$mode"
rm -rf "$out"
mkdir -p "$out/$name"
cp -L "$build/$name.so" "$out/$name/$name.so"
cp -r data "$out/$name/data"
version="$(sed -n 's/^    "version": "\(.*\)",$/\1/p' buildspec.json)"
tar -C "$out" -czf "$out/$name-$version-linux-$mode-x86_64.tar.gz" "$name"
echo "Pronto: $out/$name-$version-linux-$mode-x86_64.tar.gz"

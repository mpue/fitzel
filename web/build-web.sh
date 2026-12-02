#!/usr/bin/env bash
# ============================================================================
#  Fitzel - Browser-Player (WebAssembly, Emscripten), unter Linux
#
#  Wie web/build-web.bat: baut nur den Player fuer den Browser
#  (build/web/bin/player.js + player.wasm) und legt ihn mit der Seite neben
#  jeden Editor-Build, den es gibt (build/<name>/bin/web/) -- dort sucht ihn
#  der Web-Export ("File > Export for Web...", oder sandbox --export-web).
#
#  Voraussetzung: emsdk unter ~/emsdk (oder EMSDK setzen), cmake, ninja.
#
#  Aufruf:  web/build-web.sh          (Release)
#           web/build-web.sh debug    (mit Assertions, ohne Optimierung)
# ============================================================================
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/.."
EMSDK="${EMSDK:-$HOME/emsdk}"
[[ -f "$EMSDK/emsdk_env.sh" ]] || { echo "[Fehler] emsdk nicht gefunden: $EMSDK (EMSDK setzen)" >&2; exit 1; }
# shellcheck disable=SC1091
source "$EMSDK/emsdk_env.sh" >/dev/null 2>&1

BUILD_TYPE=Release
BUILD_DIR=build/web
if [[ "${1:-}" == "debug" ]]; then
    BUILD_TYPE=Debug
    BUILD_DIR=build/web-debug
fi

# Ein eigener Build-Ordner mit eigenen _deps: die des Desktop-Builds teilen
# hiesse dessen Objekte ueberschreiben.
if [[ ! -f "$BUILD_DIR/build.ninja" ]]; then
    emcmake cmake -S . -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
fi
cmake --build "$BUILD_DIR" --target player ${FITZEL_WEB_BUILD_ARGS:-}

# C#-Spiele: .NETs WebAssembly-Runtime mit Fitzel.dll fuer den Browser
# (sandbox/dotnet/Fitzel.Web), als _framework/ neben dem Player. Ohne .NET SDK
# fehlt sie, und der Web-Export sagt bei einem C#-Spiel, dass seine Skripte
# nicht laufen werden.
FRAMEWORK=""
if command -v dotnet >/dev/null 2>&1; then
    rm -rf "$BUILD_DIR/dotnet"
    DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 \
        dotnet publish sandbox/dotnet/Fitzel.Web/Fitzel.Web.csproj -c Release -nologo -v:q -tl:off \
        "-p:PublishDir=$PWD/$BUILD_DIR/dotnet/" --artifacts-path "$BUILD_DIR/dotnet-artifacts"
    FRAMEWORK="$BUILD_DIR/dotnet/wwwroot/_framework"
else
    echo "[Hinweis] kein .NET SDK: der Web-Player kann keine C#-Spiele starten." >&2
fi

for b in build/*/; do
    b="${b%/}"
    [[ "$b" == "$BUILD_DIR" || ! -d "$b/bin" || ! -x "$b/bin/sandbox" ]] && continue
    mkdir -p "$b/bin/web"
    cp -f "$BUILD_DIR/bin/player.js" "$BUILD_DIR/bin/player.wasm" \
          web/index.html web/fitzel-coi.js web/serve.py "$b/bin/web/"
    # Ganz ersetzt: die Dateinamen tragen ihren Hash, alte blieben sonst liegen.
    if [[ -n "$FRAMEWORK" ]]; then
        rm -rf "$b/bin/web/_framework"
        cp -r "$FRAMEWORK" "$b/bin/web/_framework"
    fi
    echo "Web-Player nach $b/bin/web kopiert."
done

echo
echo "Gebaut: $BUILD_DIR/bin/player.js + player.wasm${FRAMEWORK:+ + $FRAMEWORK}"

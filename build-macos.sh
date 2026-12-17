#!/bin/bash
# =============================================================================
#  Fitzel - nativer macOS-Build (Ninja, Release)
#
#  Das Gegenstueck zu build-linux.sh: baut mit Apple Clang aus Xcode oder den
#  Command Line Tools, ohne Xcode-Projekt. Der Build-Baum liegt unter
#  build/macos, die fertigen Programme in build/macos/bin.
#
#  Abhaengigkeiten:
#    xcode-select --install
#    brew install cmake ninja python molten-vk vulkan-loader
#    python3 -m pip install jinja2
#  MoltenVK und den Vulkan-Loader legt der Build neben die Programme; ohne sie
#  bleibt nur OpenGL 4.1, und dem reichen die Sampler fuer den Lit-Shader nicht.
#  Fuer C#-Skripte zusaetzlich (sonst baut alles ohne):
#    brew install --cask dotnet-sdk
#
#  Ohne Angabe laufen die Programme ab der macOS-Version, auf der gebaut wird.
#  Fuer aeltere Systeme beim ERSTEN Konfigurieren setzen (CMake merkt es sich):
#    MACOSX_DEPLOYMENT_TARGET=14.0 ./build-macos.sh
#
#  Aufruf:   ./build-macos.sh            alle Ziele
#            ./build-macos.sh sandbox    nur eines
# =============================================================================
set -euo pipefail

cd "$(dirname "$0")"
BUILD_DIR=build/macos

missing=()
for tool in git cmake ninja python3 "${CXX:-c++}"; do
    command -v "$tool" >/dev/null 2>&1 || missing+=("$tool")
done
xcode-select -p >/dev/null 2>&1 || missing+=("Command Line Tools (xcode-select --install)")
python3 -c 'import jinja2' >/dev/null 2>&1 || missing+=("jinja2 (python3 -m pip install jinja2)")
if ((${#missing[@]})); then
    echo "Fehlt: ${missing[*]} - siehe Kopf von $0" >&2
    exit 1
fi

cmake -S . -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release

# Jobs nach Speicher, nicht nach Kernen, wie in build-linux.sh: einzelne
# Uebersetzungseinheiten (StreetSign.cpp, main.cpp) brauchen mehrere GB.
# Rund 1,5 GB pro Job, hoechstens so viele wie Kerne.
JOBS=$(( $(sysctl -n hw.memsize) / 1610612736 ))
CORES=$(sysctl -n hw.ncpu)
((JOBS < 1)) && JOBS=1
((JOBS > CORES)) && JOBS=$CORES

# -k 0: weiterbauen, damit ein Lauf alle Fehler zeigt, nicht nur den ersten.
cmake --build "$BUILD_DIR" -j "$JOBS" ${1:+--target "$1"} -- -k 0

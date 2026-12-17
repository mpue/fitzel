#!/bin/bash
# =============================================================================
#  Fitzel - macOS-Installer bauen (.pkg)
#
#  Das Gegenstueck zu build-installer.bat und build-deb.sh: dieselben Dateien,
#  dieselben Inhalte, dieselben Komponenten -- hier als Auswahl im Installer.
#
#    Fitzel                 Editor und Player              (immer)
#    Standard-Texturen      Terrain und Strasse (ca. 280 MB)
#    Weitere Inhalte        Texturen, HDRI, Modelle (ca. 1 GB)
#
#  Alles landet in Fitzel.app, nach /Applications fuer alle Benutzer oder nach
#  ~/Applications nur fuer den eigenen -- der Installer fragt, Letzteres ohne
#  Administratorrechte. Ergebnis in build/pkg/.
#
#  Die Programme suchen assets/, content/ und den Player neben sich, deshalb
#  liegt alles zusammen in Fitzel.app/Contents/Resources/fitzel -- auch Vulkan
#  (MoltenVK und der Loader), das auf dem Mac nicht zum System gehoert. Einstellungen,
#  Fensterlayout und Wiederherstellung schreibt der Editor nach
#  ~/.local/share/fitzel, neue Projekte nach ~/Documents/Fitzel
#  (sandbox/src/UserDir.hpp) -- das Programmpaket bleibt unangetastet.
#
#  Aufruf:   ./build-pkg.sh                 Editor, Player und Inhalte
#            ./build-pkg.sh --engine-only   ohne Inhalte (content/ fehlt, oder sie aendern sich selten)
#
#  Installieren:   Doppelklick, oder
#                  sudo installer -pkg build/pkg/Fitzel-*.pkg -target /
#                  installer -pkg build/pkg/Fitzel-*.pkg -target CurrentUserHomeDirectory
#  Entfernen:      Fitzel.app in den Papierkorb, dann
#                  pkgutil --pkgs='io.github.mpue.fitzel.*' | xargs -n1 sudo pkgutil --forget
#                  (nur fuer mich installiert: pkgutil --volume ~ ..., ohne sudo)
#
#  Baut vorher sandbox und player mit build-macos.sh, damit das Paket zum
#  Quelltext passt; ist alles aktuell, kostet das ein paar Sekunden. Das Paket
#  ist nicht signiert: aus dem Netz geladen, oeffnet macOS es erst nach
#  Systemeinstellungen > Datenschutz & Sicherheit > "Trotzdem oeffnen".
# =============================================================================
set -euo pipefail
shopt -s nullglob

cd "$(dirname "$0")"
BIN=build/macos/bin
OUT=build/pkg
STAGE=$OUT/stage
CONTENT=content
APP=Fitzel.app
RES=$APP/Contents/Resources/fitzel
ID=io.github.mpue.fitzel

ENGINE_ONLY=0
case ${1:-} in
    "")            ;;
    --engine-only) ENGINE_ONLY=1 ;;
    -h|--help)     sed -n '/^#  Aufruf:/,/^#  Baut vorher/p' "$0" | sed -e '$d' -e 's/^# \{0,2\}//'; exit 0 ;;
    *)             echo "Unbekannte Option: $1 (--engine-only, --help)" >&2; exit 1 ;;
esac

for tool in pkgbuild productbuild iconutil plutil otool lipo python3; do
    command -v "$tool" >/dev/null 2>&1 ||
        { echo "$tool fehlt (Command Line Tools: xcode-select --install)." >&2; exit 1; }
done

# --- Bauen ---------------------------------------------------------------------------
./build-macos.sh sandbox
./build-macos.sh player

# --- Version ---------------------------------------------------------------------------
# x.y.z und die Commit-Nummer aus dem Header, der in die Programme gebaut wurde.
# Die vierte Stelle laesst den Installer einen neueren Build derselben Version
# als Aktualisierung erkennen.
VH=build/macos/generated/fitzel/Version.hpp
ver_part() { sed -n "s/.*kVersion$1 *= *\([0-9]*\);.*/\1/p" "$VH"; }
SHORT="$(ver_part Major).$(ver_part Minor).$(ver_part Patch)"
BUILD=$(ver_part Build)
[[ $SHORT.$BUILD =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]] ||
    { echo "Keine Version in $VH gefunden." >&2; exit 1; }
VER=$SHORT.$BUILD

# Ab welchem macOS die Programme laufen (MACOSX_DEPLOYMENT_TARGET beim Bauen,
# sonst das System, auf dem gebaut wurde) und fuer welche Prozessoren.
MINOS=$(otool -l "$BIN/sandbox" | awk '/LC_BUILD_VERSION/ {f = 1} f && $1 == "minos" {print $2; exit}')
[[ -n $MINOS ]] || { echo "Kein LC_BUILD_VERSION in $BIN/sandbox." >&2; exit 1; }
ARCHS=$(lipo -archs "$BIN/sandbox")

echo "Baue Installer fuer Fitzel $VER (${ARCHS// /, }, ab macOS $MINOS)"
rm -rf -- "$STAGE"
trap 'rm -rf -- "$STAGE"' EXIT
mkdir -p -- "$STAGE/parts" "$STAGE/resources"

# --- Hilfen -----------------------------------------------------------------------------
# put MODE SRC DEST: eine Datei ins Paket, DEST relativ zu dessen Wurzel.
# (BSDs install kennt kein -D, daher der Ordner vorweg.)
put() { mkdir -p -- "$(dirname "$ROOT/$3")"; install -m "$1" -- "$2" "$ROOT/$3"; }
put_tree() {   # put_tree SRC DEST: rekursiv, Datei fuer Datei
    local f
    while IFS= read -r -d '' f; do put 644 "$f" "$2/${f#"$1"/}"; done \
        < <(find "$1" -type f ! -name .DS_Store -print0)
}
begin() {      # begin PAKET: frische Paketwurzel
    ROOT=$STAGE/$1
    rm -rf -- "$ROOT"
    mkdir -p -- "$ROOT"
}
# finish PAKET: Teilpaket nach $STAGE/parts. Alle installieren nach
# /Applications (oder ~/Applications) -- die Inhalte also IN Fitzel.app.
finish() {
    local pkg=$1 plist=$STAGE/$1.plist
    # Ordner 755, Dateien 644, unabhaengig von der umask -- was ausfuehrbar
    # hingelegt wurde, bleibt es (755).
    find "$ROOT" -type d -exec chmod 755 {} +
    find "$ROOT" -type f ! -perm -u+x -exec chmod 644 {} +
    find "$ROOT" -type f -perm -u+x -exec chmod 755 {} +
    xattr -cr "$ROOT"
    # Fitzel.app als gewoehnliche Dateien, nicht als Bundle (leere Liste statt
    # dessen, was pkgbuild selbst finden wuerde). Als Bundle ersetzte ein
    # Update die ganze App und loeschte die Inhalte, die die anderen Teilpakete
    # hineingelegt haben; "update" statt "upgrade" installiert dagegen gar
    # nichts, solange keine App da ist. Und ein verschiebbares Bundle sucht der
    # Installer per Spotlight -- etwa das in build/pkg/stage -- statt nach
    # /Applications zu gehen. So entfernt ein Update nur, was in der Quittung
    # desselben Teilpakets stand und nun fehlt.
    printf '<plist version="1.0"><array/></plist>\n' > "$plist"
    pkgbuild --quiet --root "$ROOT" --component-plist "$plist" \
             --identifier "$ID.$pkg" --version "$VER" \
             --install-location /Applications "$STAGE/parts/$pkg.pkg"
    echo "  $pkg  ($(du -h -- "$STAGE/parts/$pkg.pkg" | cut -f1))"
}

# =========================================================================================
#  Fitzel.app
# =========================================================================================
begin engine
put 755 "$BIN/sandbox"                "$RES/sandbox"
put 755 "$BIN/player"                 "$RES/player"
# Vulkan bringt der Mac nicht mit: MoltenVK, der Loader und dessen Verweis auf
# MoltenVK legt der Build neben die Programme (sandbox/CMakeLists.txt). Ohne sie
# bliebe nur OpenGL 4.1, und dessen 16 Sampler reichen dem Lit-Shader nicht.
for f in libvulkan.1.dylib libMoltenVK.dylib; do
    [[ -f $BIN/$f ]] ||
        { echo "$BIN/$f fehlt: brew install molten-vk vulkan-loader, dann noch einmal." >&2; exit 1; }
    put 755 "$BIN/$f" "$RES/$f"
done
put 644 "$BIN/MoltenVK_icd.json" "$RES/MoltenVK_icd.json"
for f in "$BIN"/*-LICENSE.txt; do put 644 "$f" "$RES/${f##*/}"; done
put 644 docs/third-party-licenses.md  "$RES/third-party-licenses.md"
put 644 docs/lua-scripting.md         "$RES/lua-scripting.md"
put 644 README.md                     "$RES/README.md"
# Shader und Skripte aus dem Repository, nicht aus bin/: der Build kopiert nur
# HINEIN, ein im Repo geloeschtes Skript lebt dort weiter. Die Gamepad-
# Zuordnungen kommen aus dem Build -- FetchContent holt sie, im Repo sind sie nicht.
put_tree sandbox/assets "$RES/assets"
put 644 images/splash.png                  "$RES/assets/splash.png"
put 644 "$BIN/assets/gamecontrollerdb.txt" "$RES/assets/gamecontrollerdb.txt"
for f in sandbox/scripts/*.lua; do put 644 "$f" "$RES/scripts/${f##*/}"; done
put 644 installer/CONTENT-LICENSES.txt "$RES/content/CONTENT-LICENSES.txt"

# Ein Skript als Programm des Bundles, wie /usr/bin/fitzel im .deb: das Programm
# stellt sein Arbeitsverzeichnis ueber argv[0] auf den eigenen Ordner
# (Startup.cpp), und der muss Resources/fitzel sein, nicht Contents/MacOS --
# GLFW wechselt beim Start eines Programms in Contents/MacOS ohnehin nach
# Contents/Resources. Aus dem Finder gestartet ist PATH nur /usr/bin:/bin; das
# Video-Import ruft ffmpeg, der Editor Blender, beide meist aus Homebrew.
mkdir -p -- "$ROOT/$APP/Contents/MacOS"
cat > "$ROOT/$APP/Contents/MacOS/Fitzel" <<'EOF'
#!/bin/sh
PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
export PATH
exec "$(cd "$(dirname "$0")/../Resources/fitzel" && pwd)/sandbox" "$@"
EOF
chmod 755 "$ROOT/$APP/Contents/MacOS/Fitzel"

# fitzel.ico enthaelt jede Groesse schon als PNG; die werden nur herausgeschnitten
# und unter den Namen abgelegt, die iconutil erwartet (@2x = doppelte Pixel).
python3 - images/fitzel.ico "$STAGE/Fitzel.iconset" <<'EOF'
import os, struct, sys
data = open(sys.argv[1], 'rb').read()
os.makedirs(sys.argv[2], exist_ok=True)
names = {16: ['16x16'], 32: ['16x16@2x', '32x32'], 64: ['32x32@2x'],
         128: ['128x128'], 256: ['128x128@2x', '256x256'], 512: ['256x256@2x', '512x512']}
for i in range(struct.unpack_from('<H', data, 4)[0]):
    w, _, _, _, _, _, size, off = struct.unpack_from('<BBBBHHII', data, 6 + 16 * i)
    png = data[off:off + size]
    if png.startswith(b'\x89PNG'):
        for n in names.get(w or 256, []):
            open(f'{sys.argv[2]}/icon_{n}.png', 'wb').write(png)
EOF
mkdir -p -- "$ROOT/$APP/Contents/Resources"
iconutil -c icns -o "$ROOT/$APP/Contents/Resources/Fitzel.icns" "$STAGE/Fitzel.iconset"

cat > "$ROOT/$APP/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>     <string>en</string>
    <key>CFBundleExecutable</key>            <string>Fitzel</string>
    <key>CFBundleIconFile</key>              <string>Fitzel</string>
    <key>CFBundleIdentifier</key>            <string>$ID</string>
    <key>CFBundleInfoDictionaryVersion</key> <string>6.0</string>
    <key>CFBundleName</key>                  <string>Fitzel</string>
    <key>CFBundleDisplayName</key>           <string>Fitzel</string>
    <key>CFBundlePackageType</key>           <string>APPL</string>
    <key>CFBundleShortVersionString</key>    <string>$SHORT</string>
    <key>CFBundleVersion</key>               <string>$VER</string>
    <key>LSMinimumSystemVersion</key>        <string>$MINOS</string>
    <key>LSApplicationCategoryType</key>     <string>public.app-category.developer-tools</string>
    <key>NSHighResolutionCapable</key>       <true/>
    <key>NSHumanReadableCopyright</key>      <string>MIT License, see Contents/Resources/fitzel/README.md</string>
</dict>
</plist>
EOF
plutil -lint -s "$ROOT/$APP/Contents/Info.plist"
finish engine

# =========================================================================================
#  Inhalte -- wie in installer/fitzel.iss
# =========================================================================================
# Jedes Muster nimmt die .meta des Assets mit, die die ID haelt, ueber die
# Projekte es finden. Pro Textursatz nur, was die Engine liest: Farbe und
# OpenGL-Normal-Map. Fehlt etwas, wird nicht gepackt: ein halber Inhalt waere
# schlimmer als keiner.
missing=()
put_glob() {   # put_glob ZIELORDNER MUSTER...
    local dest=$1 pat f any
    shift
    for pat in "$@"; do
        any=0
        for f in $CONTENT/$pat; do put 644 "$f" "$RES/$dest/${f##*/}"; any=1; done
        ((any)) || missing+=("$CONTENT/$pat")
    done
}
tex() { put_glob content/textures "textures/$1_diff*_4k.*" "textures/$1_nor_gl_4k.$2*"; }
check_missing() {
    ((${#missing[@]})) || return 0
    echo "Fehlt in $CONTENT/ - $1 wird nicht gebaut (oder --engine-only):" >&2
    printf '  %s\n' "${missing[@]}" >&2
    exit 1
}

if ((!ENGINE_ONLY)); then
    begin content-base
    # Terrain-Schichten und die Standard-Oberflaeche der Strasse.
    tex coast_sand_01    png
    tex aerial_rocks_01  png
    tex rocky_terrain_02 png
    tex snow_02          png
    tex asphalt_02       png
    put_glob content/textures "textures/road_puddles.png*" "textures/road_wet_grain.png*"
    check_missing "Standard-Texturen"
    finish content-base

    begin content-more
    tex asphalt_04             png
    tex brown_mud_leaves_01    png
    tex concrete_block_wall_03 png
    tex cracked_concrete_02    png
    tex forest_leaves_02       png
    tex gray_rocks             png
    tex marble_cliff_03        exr
    tex marble_cliff_04        png
    tex moon_flat_macro_02     png
    tex rocky_trail            exr
    put_glob content/textures "textures/cowboy_town_hall_4k.exr*"
    put_glob content/models   "models/boulder_01_4k.glb*" "models/Camera_01_4k.glb*" \
                              "models/Bark001_2K-JPG_*"   "models/LeafSet024_1K-JPG_*"
    check_missing "Weitere Inhalte"
    finish content-more
fi

# =========================================================================================
#  Der Installer: die Teilpakete als Auswahl, Texte deutsch und englisch
# =========================================================================================
for lang in de en; do
    mkdir -p -- "$STAGE/resources/$lang.lproj"
    cp LICENSE "$STAGE/resources/$lang.lproj/License.txt"
done
cat > "$STAGE/resources/de.lproj/Localizable.strings" <<'EOF'
"engine" = "Fitzel Editor und Player";
"engine.desc" = "Der Editor, der Player für exportierte Spiele, Shader und Lua-Skripte.";
"content" = "Freie Inhalte (CC0)";
"content.desc" = "Texturen, eine HDRI und Modelle von Poly Haven und ambientCG.";
"base" = "Standard-Texturen";
"base.desc" = "Die Texturen für Terrain und Straße, mit denen ein neues Projekt beginnt (ca. 280 MB).";
"more" = "Weitere Inhalte";
"more.desc" = "Weitere Texturen, eine HDRI und zwei Modelle (ca. 1 GB).";
EOF
cat > "$STAGE/resources/en.lproj/Localizable.strings" <<'EOF'
"engine" = "Fitzel editor and player";
"engine.desc" = "The editor, the player for exported games, shaders and Lua scripts.";
"content" = "Free content (CC0)";
"content.desc" = "Textures, an HDRI and models from Poly Haven and ambientCG.";
"base" = "Default textures";
"base.desc" = "The terrain and road textures a new project starts with (about 280 MB).";
"more" = "More content";
"more.desc" = "More textures, an HDRI and two models (about 1 GB).";
EOF

# Ohne Inhalte bleibt nur der Editor, und eine Auswahl aus einem Punkt braucht
# keinen Schritt "Anpassen".
if ((ENGINE_ONLY)); then
    CUSTOMIZE=never
    CONTENT_OUTLINE=
    CONTENT_CHOICES=
else
    CUSTOMIZE=allow
    CONTENT_OUTLINE='
        <line choice="content">
            <line choice="base"/>
            <line choice="more"/>
        </line>'
    CONTENT_CHOICES="
    <choice id=\"content\" title=\"content\" description=\"content.desc\"/>
    <choice id=\"base\" title=\"base\" description=\"base.desc\">
        <pkg-ref id=\"$ID.content-base\"/>
    </choice>
    <choice id=\"more\" title=\"more\" description=\"more.desc\">
        <pkg-ref id=\"$ID.content-more\"/>
    </choice>
    <pkg-ref id=\"$ID.content-base\" version=\"$VER\">content-base.pkg</pkg-ref>
    <pkg-ref id=\"$ID.content-more\" version=\"$VER\">content-more.pkg</pkg-ref>"
fi

# enable_currentUserHome: "Nur fuer mich installieren" nach ~/Applications,
# ohne Administratorrechte -- wie PrivilegesRequired=lowest im Windows-Setup.
# Der Editor ist fest gewaehlt (enabled="false"), die Inhalte vorgewaehlt.
cat > "$STAGE/distribution.xml" <<EOF
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>Fitzel $SHORT</title>
    <license file="License.txt"/>
    <options customize="$CUSTOMIZE" require-scripts="false" hostArchitectures="${ARCHS// /,}"/>
    <domains enable_localSystem="true" enable_currentUserHome="true" enable_anywhere="false"/>
    <volume-check>
        <allowed-os-versions><os-version min="$MINOS"/></allowed-os-versions>
    </volume-check>
    <choices-outline>
        <line choice="engine"/>$CONTENT_OUTLINE
    </choices-outline>
    <choice id="engine" title="engine" description="engine.desc" enabled="false" selected="true">
        <pkg-ref id="$ID.engine"/>
    </choice>
    <pkg-ref id="$ID.engine" version="$VER">engine.pkg</pkg-ref>$CONTENT_CHOICES
</installer-gui-script>
EOF

PKG=$OUT/Fitzel-$VER.pkg
productbuild --quiet --distribution "$STAGE/distribution.xml" \
             --resources "$STAGE/resources" --package-path "$STAGE/parts" "$PKG"
echo "Fertig: $PKG  ($(du -h -- "$PKG" | cut -f1))"

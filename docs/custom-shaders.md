# Eigene Shader

Fitzel lässt eigene Shader an zwei Stellen zu:

- **Material-Shader** bestimmen, *was eine Oberfläche ist*: Basisfarbe, Normale,
  Rauigkeit, Metall, Okklusion, Leuchten und Deckkraft, Pixel für Pixel.
- **Post-Shader** bearbeiten *das ganze Bild*: entweder als lineares HDR-Bild vor dem
  Tonemapping oder als fertiges Bild danach.

Beide schreibt man als GLSL-Text oder baut sie als Node-Graph. Der Graph ist nur eine
zweite Art, denselben Text zu schreiben: Er wird zu genau dem GLSL übersetzt, das man
auch tippen würde, und läuft durch denselben Compiler, dieselbe Fehlerliste und dieselbe
Bibliothek. Ein Graph lässt sich jederzeit als Code ansehen oder endgültig in Code
umwandeln.

Ein Shader ist eine Datei `<projekt>/shaders/<name>.fshader` (JSON, Asset-Typ *Shader*
mit `.meta`). OpenGL und Vulkan bekommen denselben Text; die Prüfwerkzeuge laufen auf
beiden Backends.

## Der Shader-Editor

*View > World > Shader Editor*, oder aus dem Materials-Panel (Abschnitt *Shader*:
*New shader…* / *Edit…*), aus dem Post-Panel (*Custom effects*: *New effect…* / *Edit*)
und per Doppelklick auf eine `.fshader`-Datei im Assets-Panel.

- **Links** der Code oder der Graph, **rechts** die Vorschau, die Werte, die die Vorschau
  für die Parameter benutzt, (im Graph-Modus) die Einstellungen des gewählten Knotens,
  die Problemliste und eine Referenz.
- **Live**: Jede Änderung wird kompiliert, sobald das Tippen eine halbe Sekunde ruht oder
  ein Kabel gezogen ist, und geht sofort in die Bibliothek. Jedes Material, das den Shader
  trägt, und der Post-Stack der Szene zeigen die Änderung im Viewport. Was nicht kompiliert,
  steht in der Problemliste (Klick springt zur Zeile) und ist im Code unterkringelt bzw.
  im Graph rot umrandet; gezeichnet wird so lange die letzte Fassung, die kompiliert hat.
  *Save* (Strg+S) schreibt die Datei.
- **Vorschau**: Material-Shader zeichnet der Renderer selbst auf Kugel, Würfel, Fläche
  oder Zylinder, mit Sonne, Kaskadenschatten, Himmelslicht aus einer Studio-Kuppel und
  einer Probe zum Spiegeln. Die Vorschau zeigt also, wie das Material in der Welt
  aussieht. Post-Shader laufen über eine kleine Studioszene mit echter Tiefe, an der
  Stelle der Kette, für die sie geschrieben sind. Drehen per Ziehen oder mit den Pfeilen;
  *Animate* lässt die Uhr (`fz_Time`) laufen.
- **Code**: GLSL-Hervorhebung; die Vervollständigung (ab zwei Buchstaben oder mit
  Strg+Leertaste) kennt GLSL, die `fz_`-Bibliothek, die Felder von `s.` und die eigenen
  Parameter, jeweils mit Signatur und einer Zeile Erklärung. Tab oder Enter übernimmt
  das Wort. Die *Reference* rechts setzt Namen per Klick am Cursor ein.
- **Graph**: Rechtsklick (oder Tab) auf freie Fläche öffnet das Knotenmenü mit Suche (Enter
  nimmt den ersten Treffer). Ein Kabel zieht man von Pin zu Pin, oder man **klickt** einen
  Pin und dann den anderen. Ein Kabel, das man ins Leere zieht, öffnet das Menü gefiltert
  auf Knoten, die es annehmen; der neue Knoten kommt verkabelt an. Ein Kabel zieht man
  von seinem Eingang wieder ab. Werte setzt man per Klick auf den Wert am Knoten oder im
  Inspektor rechts. Entf/X löscht, Strg+D dupliziert, Strg+C/V kopiert und fügt ein
  (auch zwischen Shadern), F rahmt die Auswahl, Pos1 alles, Rahmen ziehen wählt aus, das
  Mausrad zoomt, mittlere oder rechte Taste (oder Leertaste + links) verschiebt.
  *Arrange* ordnet den Graph in Spalten. Strg+Z/Strg+Y machen Graph-Änderungen rückgängig.

## Material-Shader

Ein Material-Shader ist eine Funktion:

```glsl
// Parameter: Uniforms, der Kommentar sagt, wie das Material sie zeigt.
uniform vec3  uTint;      // @color @default(1, 0.5, 0.2) @label(Glow colour)
uniform float uSpeed;     // @range(0, 5) @default(1)
uniform sampler2D uMask;  // ein Texturslot

void surface(inout Surface s) {
    float m = texture(uMask, s.uv + vec2(s.time * uSpeed, 0.0)).r;
    s.albedo   = mix(s.albedo, fz_srgbToLinear(uTint), m);
    s.emission = fz_srgbToLinear(uTint) * m * 4.0;
}
```

`surface()` bekommt das Material so, wie das Materials-Panel es eingerichtet hat (Textur
mal Tint, linear, die Normale mit Normalmap, Rauigkeit, Metall, ORM-Okklusion). Was die
Funktion zurückgibt, ist von da an das Material. Alles, was der Renderer mit einer
Oberfläche macht, passiert weiterhin: Sonne und Kaskaden, Lampen und ihre Schatten,
Himmelslicht, Probe- und Bildschirmspiegelungen, Nebel, Regen, Wunden.

| Feld | | |
|---|---|---|
| `position` | vec3, ein | Weltposition des Pixels |
| `objectPosition` | vec3, ein | Ursprung des Objekts |
| `viewDir` | vec3, ein | zum Auge hin, Länge 1 |
| `geometryNormal` | vec3, ein | Normale des Meshes (zum Auge gedreht, wenn beidseitig) |
| `uv` | vec2, ein | Texturkoordinaten des Meshes |
| `time` | float, ein | Sekunden (= `fz_Time`) |
| `albedo` | vec3, aus | Basisfarbe, **linear** (`fz_srgbToLinear` für eine gewählte Farbe) |
| `alpha` | float, aus | Deckkraft 0..1 (*Blend*: durchsichtig, *Cutout*: ausgeschnitten) |
| `normal` | vec3, aus | Shading-Normale, Welt, Länge 1 |
| `roughness` | float, aus | 0 Spiegel .. 1 Kreide |
| `metallic` | float, aus | 0 Dielektrikum .. 1 Metall |
| `occlusion` | float, aus | Verdunkelung des Umgebungslichts 0..1 |
| `emission` | vec3, aus | eigenes Licht, linear, nach der Beleuchtung addiert |

**Einem Objekt geben:** Ein Objekt trägt immer ein Material, der Shader kommt über das
Material. Am schnellsten geht das im Inspektor: Die Materialliste des Objekts (und die
eines jeden Modellteils) führt unter den Materialien den Abschnitt *Shaders* mit allen
Material-Shadern des Projekts. Ein Klick gibt dem Objekt das Material, das nach dem Shader
heißt und ihn trägt; gibt es das noch nicht, wird es angelegt (mit den Standardwerten des
Shaders, gespeichert wie jedes Material). Materialien mit Shader stehen in der Liste mit
dem Shadernamen in Klammern. Im Shader-Editor macht *Use on selection* dasselbe für alle
gewählten Objekte mit Material-Komponente, als ein Undo-Schritt. Wer mehrere Varianten
eines Shaders braucht (andere Farben, andere Texturen), legt im Materials-Panel weitere
Materialien an und wählt dort unter *Shader* denselben Shader.

Der Shader wird **in** `lit.frag` kompiliert: Alles, was `lit.frag` deklariert, ist sichtbar.
Die Parameter des Nutzers werden beim Einbau umbenannt (Präfix `fzu_`), sodass ein eigenes
`uTint` nicht mit dem gleichnamigen Uniform von `lit.frag` kollidiert; Meldungen des
Compilers erscheinen wieder mit den eigenen Namen. Eigene Hilfsfunktionen mit einem
Präfix versehen (`my_noise`), dann kollidiert auch sonst nichts.

Ausschnitte (Löcher) über `s.alpha` und den Alpha-Modus *Cutout* des Materials, nicht mit
`discard`: Der Renderer verwirft das Pixel am Ende von `lit.frag`, nachdem alle
Ableitungen genommen sind.

**Was den eigenen Code nicht sieht:** die Schattenpässe (sie zeichnen mit eigenen
Tiefenshadern und kennen nur Deckkraft, Cutout und Textur-Alpha des Materials), die
Bewegungsvektoren und der Pfadtracer bzw. das Light-Grid-Backen (sie lesen die
Grundwerte des Materials). Ein Shader, der Löcher in eine Wand schneidet, wirft also
den Schatten der ganzen Wand.

## Post-Shader

```glsl
uniform float uStrength;  // @range(0, 1) @default(1)

vec4 effect(vec2 uv) {
    vec3 c = fz_scene(uv);
    return vec4(vec3(fz_luminance(c)), uStrength);   // Graustufen, nach Stärke
}
```

`rgb` ist die neue Farbe, `a` sagt, wie viel davon das Bild darunter ersetzt (1 ganz,
0 gar nicht). Die Stufe wählt man im Editor:

- **Before tonemap (HDR)**: nach dem TAA, vor Bloom, Belichtungsmessung und Tonemapping.
  Das Bild ist Licht (eine Lampe 20, eine weiße Wand in der Sonne 3). Hierher gehört
  alles Physikalische: Nebel, Hitzeflimmern, ein Farbstich, den das Tonemapping noch
  abrunden soll.
- **After tonemap (display)**: nach Composite und Bewegungsunschärfe, vor FXAA. Das Bild
  ist fertig (0..1, `fz_Display == 1`). Hierher gehört ein Look: Grading, Vignette,
  Rahmen, Pixel-Art, Tusche-Outlines.

Eingaben: `fz_scene(uv)`, `fz_depth(uv)` (Tiefenpuffer), `fz_linearDepth(uv)` (Meter),
`fz_worldPos(uv)`, `fz_isSky(uv)`, `fz_Resolution`, `fz_Texel`, `fz_CameraPos`,
`fz_InvViewProj`, `fz_Near`/`fz_Far`, `fz_Time`, die Texturen `fz_Scene`/`fz_Depth`.

Der Post-Stack einer Szene steht im Post-Panel unter *Custom effects*: Shader aus dem
Projekt hinzufügen, an/aus, Reihenfolge per Pfeil, eigene Parameterwerte je Eintrag. Er
wird mit der Szene gespeichert (`"postShaders"` in den Settings) und läuft auch im
exportierten Spiel. Ansichten mit ausgeschaltetem Post FX zeigen ihn nicht.

## Parameter

Jedes `uniform` (außer `fz_*`) ist ein Parameter, auch mehrere in einer Zeile
(`uniform vec4 uA; uniform vec4 uB;`) und Listen (`uniform float uA, uB;`). Der Kommentar
dahinter beschreibt ihn — bei mehreren in einer Zeile alle, ein `@label` aber nur, wenn die
Zeile einen einzigen Parameter deklariert:

| Annotation | |
|---|---|
| `@color` | vec3 als Farbwähler (Werte wie gesehen, sRGB) |
| `@range(lo, hi)` | float/int als Schieber in diesem Bereich |
| `@default(…)` | Startwert; eine Zahl füllt einen Vektor |
| `@label(Name)` | Anzeigename (sonst aus dem Namen: `uGlowColour` → „Glow colour“) |

Typen: `float`, `int`, `bool`, `vec2`, `vec3`, `vec4`, `sampler2D`. Jedes Material, das den
Shader trägt, setzt seine eigenen Werte (Materials-Panel, Abschnitt *Shader*); ein Wert,
der auf den Standard zurückgesetzt wird, verschwindet aus der Datei, sodass eine
spätere Änderung des Standards im Shader ihn wieder erreicht. Ein leerer Texturslot
liest Weiß.

Texturen eines Material-Shaders liegen auf den Units 14, 15, 5, 6, 8, 9, 10, 11 (in der
Reihenfolge ihrer Deklaration, siehe [invariants.md](invariants.md)), höchstens acht; die
eines Post-Shaders ab Unit 2.

## Die fz_-Bibliothek

| | |
|---|---|
| `fz_Time`, `fz_PI` | Sekunden, π |
| `fz_hash(p)`, `fz_hash2(p)` | Zufall 0..1 je ganzzahliger Zelle (PCG, nicht `sin`: gleich auf beiden Backends) |
| `fz_noise(vec2/vec3)` | glatte Value-Noise 0..1 |
| `fz_fbm(p, octaves)` | mehrere Noise-Größen übereinander |
| `fz_voronoi(vec2)` | Zellen: x Abstand zum nächsten Zentrum, y Zufallswert der Zelle |
| `fz_luminance`, `fz_srgbToLinear`, `fz_linearToSrgb`, `fz_rgbToHsv`, `fz_hsvToRgb` | Farbe |
| `fz_remap(v, a, b, c, d)`, `fz_rotate(p, winkel, zentrum)` | Formen |
| `fz_tangentToWorld(t, s)`, `fz_normalMap(map, uv, stärke, s)` | Normalmaps ohne gespeicherte Tangenten (nur Material) |
| `fz_triplanar(tex, pos, normal, skala)` | Textur von drei Seiten projiziert (nur Material) |
| `fz_fresnel(s, potenz)` | 0 zum Auge, 1 am Rand (nur Material) |

## Der Node-Graph

Werte haben Typen (float, vec2, vec3, vec4, Textur). Zwischen Zahlentypen wandelt ein
Kabel so, wie man es von Hand täte: ein float füllt alle Komponenten, ein längerer
Vektor wird gekürzt, ein kürzerer mit 0 (und w mit 1) aufgefüllt. Rechenknoten nehmen,
was sie bekommen, ihr Ergebnis ist der breiteste Eingang (float × Farbe = Farbe).

Knoten (63, nach Kategorie): **Input** (UV, Weltposition, Objektposition, Normale,
Blickrichtung, Material, Zeit, Kamera; für Post: Szenenfarbe, Szenentiefe, Bildschirm),
**Value** (Zahl, Vektor 2/3/4, Farbe), **Parameter** (Zahl, Farbe, Vektor, Textur),
**Math** (Add … Remap, Length, Dot, Cross, Reflect …), **Vector** (Split, Combine),
**Texture** (Sample, Normal map, Triplanar), **Procedural** (Noise, Fractal noise, Cells,
Checker, Gradient, Random), **UV** (Tiling and offset, Panner, Rotate, Polar), **Colour**
(HSV, Luminance, Contrast, sRGB ↔ linear), **Effect** (Fresnel), **Output** (Surface output,
Post output), **Other** (Comment). Ein Eingang des *Surface output*, an dem kein Kabel
hängt, lässt den Wert des Materials stehen.

Im Graph-Modus steht in der Datei auch der erzeugte Code; beim Laden wird er aus dem
Graph neu erzeugt, sodass eine Datei aus einem älteren Knotenkatalog das heutige GLSL
bekommt.

### Beispiele

*File > New material shader* bzw. *New post shader > Node graph, from an example* legt
einen fertigen Graph als neue Datei im Projekt an. Jeder hat einen Kommentar-Knoten, der
erklärt, wie er funktioniert, und benannte Parameter, die jedes Material (bzw. jeder
Eintrag im Post-Stack) für sich einstellt:

| Beispiel | Art | Zeigt |
|---|---|---|
| Lava flow | Material | Fraktales Rauschen über der Weltposition, mit der Zeit treibend; Risse über *Smooth step*, Leuchten über *Emission* |
| Snow cover | Material | Schnee auf allem, was nach oben zeigt (Y der Normale + Rauschen), über dem eigenen Material samt Textur (*Material*-Eingang); glättet die Normalmap |
| Rust | Material | Eine Maske steuert drei Ausgänge: blankes Metall (glatt, metallisch) gegen Rost (rau, braun) |
| Tiles | Material | Fliesen aus den UVs: *Floor* nummeriert, *Fraction* findet die Fuge, *Random* je Fliese verschiebt Farbton und Helligkeit; Fugen rau und verschattet (*Occlusion*) |
| Force field | Material | Randleuchten (*Fresnel*), treibende Zellkanten (*Cells*) und eine Welle, die am Objekt hochläuft; mit Alpha-Modus *Blend* durchsichtig |
| Vignette and grain | Post, nach dem Tonemapping | Dunkle Ecken über *Gradient* (Radial), Filmkorn per Pixel und Frame (*Random*, *Screen*, *Time*) |
| Depth haze | Post, vor dem Tonemapping | Dunst nach Entfernung (*Scene depth*, Meter), Himmel ausgenommen |
| Posterize | Post, nach dem Tonemapping | Helligkeit in wenige Stufen gerundet, Farbtöne bleiben |
| Heat shimmer | Post, vor dem Tonemapping | Bildflimmern über heißem Boden: eine verschobene UV in *Scene colour* |

Die Beispiele sind im Code gebaut (`ShaderGraphExamples.cpp`), nicht als Dateien
mitgeliefert: Ändert sich ein Knotentyp so, dass ein Beispiel nicht mehr stimmt, schlägt
`customshadercheck` fehl. Er baut jedes Beispiel, kompiliert es auf dem Backend, schreibt
es als `.fshader` und liest es zurück, und zeichnet es (Bilder `example_*.png` und die
Dateien unter `examples/` im Ausgabeordner).

## Technik

- `CustomShader.hpp/.cpp`: Datei, Parameter-Parser, Zusammenbau (Material:
  `lit.frag` mit `#define FITZEL_CUSTOM_SURFACE` und dem Code an der Marke
  `@@FITZEL_CUSTOM_SURFACE_CODE@@`; Post: `assets/shaders/custom/post.frag`), Kompilieren,
  Vorlagen, Bibliothek (`customshader::Library`).
- Der Code des Nutzers steht für den Compiler hinter `#line 1 7` (Quelltext Nummer 7).
  NVIDIAs GL-Compiler (`7(12) : error …`), glslang (`ERROR: 7:12: …`) und Mesa werden
  zurück auf die Zeile des Nutzers gelesen; Meldungen aus dem Engine-Teil stehen ohne
  Zeile in der Liste.
- `assets/shaders/custom/`: `common.glsl` (die fz_-Bibliothek), `surface.glsl` (die
  `Surface`-Struktur und ihre Helfer), `post.frag` (der Rahmen eines Post-Passes).
- `ShaderGraph.hpp/.cpp`: Modell, Katalog, Typauflösung, Übersetzung nach GLSL.
- `ShaderEditor`, `ShaderGraphCanvas`, `ShaderParamsUi`, `ShaderPreview`, `GlslLanguage`:
  der Editor (nur Editor-Build).
- Die Materialien: `MaterialDef::shaderId` und `shaderValues` (`.fmat`: `"shader"`,
  `"shaderValues"`); `scenesubmit::submit` baut das Material auf dem Programm des Shaders,
  sonst auf `lit`. Ein Shader, der nicht kompiliert, fällt auf das Standardmaterial zurück.
- Der Post-Stack: `PostChain::setUserPasses`.
- Frame-Zustand, den `main` direkt auf `lit` setzt (Wolken- und Bergschatten), bekommen
  die Material-Shader ebenso (`Library::forEachProgram`), dazu `fz_Time`.
- Im Browser (WebGL2) gilt das Sampler-Budget von `lit.frag` (16 je Stufe): Ein
  Material-Shader mit eigenen Texturen kann dort nicht kompilieren und wird als
  Standardmaterial gezeichnet.

## Prüfen

```
cd build/linux/bin && ./customshadercheck [ausgabeordner]
cd build/linux/bin && FITZEL_RHI=vulkan ./customshadercheck [ausgabeordner]
cd build/linux/bin && ./shadergraphcanvascheck
```

`customshadercheck`: alle Vorlagen, jeder Knoten des Katalogs in jeder Art, für die er
gedacht ist, Fehlerzeilen, Parameter, Datei- und Graph-Rundreise, gezeichnete Kugeln und
Post-Pässe, die Beispiel-Graphen (Bilder in den Ausgabeordner), und dass ein `float`
hinter einem `vec3`-Parameter seinen Wert behält -- auch in einem Programm, das den
Platz eines eben zerstörten bekommt (unter Vulkan las es seine letzten Uniforms früher
durch das zwischengespeicherte Descriptor-Set des alten als 0). `shadergraphcanvascheck`: die Graph-Leinwand
und der Code-Editor mit simulierter Maus und Tastatur, ohne GPU.

`FITZEL_SHADER_EDIT="<Shadername>[|code][|full][|materials][|post][|use=<Objekt>]"`
öffnet den Shader-Editor nach dem Laden eines Projekts auf diesem Shader (für
Screenshots); `|code` zeigt bei einem Graph den erzeugten Code, `|full` legt den Editor in
die Fläche der 3D-Ansicht, `|materials` öffnet das Materials-Panel auf dem ersten Material,
das ihn trägt, `|post` das Post-Panel, `|use=<Objekt>` wählt das Objekt dieses Namens, sobald
es geladen ist, und drückt *Use on selection* (das Log sagt, für wie viele Objekte).

Das Materials-Panel zeichnet die Vorschau eines Materials mit eigenem Shader ebenfalls mit
dem Renderer (`ShaderPreview`); die Vorschau der übrigen Materialien bleibt
`matpreview.frag`.

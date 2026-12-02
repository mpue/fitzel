# Fitzel — Invarianten

Regeln, die **zwischen** Dateien gelten und deshalb in keiner einzelnen stehen
können. Wer eine davon bricht, liest in dem Moment fast nie die Datei, die sie
erklärt — das ist der ganze Grund für diese Seite.

Nichts hier ist geplant oder gewünscht; jede Zeile ist am Code geprüft, mit
Fundstelle. Was eine Datei ihrem eigenen Leser bereits sagt, steht hier nicht
noch einmal — sondern wird verlinkt.

Alle acht teilen eine Eigenschaft: **ein Verstoß ist unsichtbar.** Nichts stürzt
ab, nichts wird rot. Der Effekt bleibt aus, die Farbe sitzt auf dem falschen
Face, der Export lädt nichts mehr, der Schatten verschwindet — Wochen später und
weit weg von der Änderung, die es verursacht hat.

---

## 1. Texture-Units

**Units sind pro Material, nicht global.** `Material::setTexture(name, tex, unit)`
setzt die Sampler-Uniform *und* bindet die Textur, und `apply()` macht beides bei
jedem Draw neu. Zwei Materialien dürfen dieselbe Unit verschieden belegen — es
gibt nur zwei harte Grenzen:

1. Nicht mit dem kollidieren, was der **Renderer bei jedem Draw** bindet.
2. Nicht mit sich selbst kollidieren.

### Was der Renderer für jedes Material bindet

Diese Units sind für Materialien **gesperrt** (`Renderer.hpp`, Zeilen 80–96):

| Unit | Was | Konstante |
| ---- | --- | --------- |
| 2 | `uEnvProbe` (samplerCube, immer gebunden) | `kEnvProbeUnit` |
| 7 | `uShadowMap` (Cascade-Depth-Array) | `kShadowMapUnit` |
| 12 | `uShadowArr` (Punkt- und Spot-Schatten, alle Würfelseiten in einem Array) | `kPointShadowUnit` |
| 16, 17 | `uIrradiance`, `uPrefilter` (IBL) | `kIrradianceUnit`, `kPrefilterUnit` |
| 24–26 | `uLightGridR/G/B` | `kLightGridUnit` |
| 30 | `uLightGridReach` (wie weit jede Probe entlang der Achsen sieht) | `kLightGridReachUnit` |

Env-Probe und IBL sind *immer* gebunden, auch wenn niemand sie liest — ein
ungebundener Sampler liest Unit 0, und ein `samplerCube` und ein `sampler2D` auf
derselben Unit sind ein Typkonflikt.

### Was Materialien selbst belegen

| Unit | Was | Wer |
| ---- | --- | --- |
| 0 | `uTexture` (Basisfarbe) | Objekt, Straße, Brücke, Billboard |
| 1 | `uNormalMap` | Objekt, Straße |
| 3 | `uEmissionMap` | Objekt, Straße, Straßen-Decals |
| 4 | `uWetMap` | nur Straße |
| 3,4,5,6,8,9 | `uLayerTex[n]` — Terrain-Albedo-Layer (`terrainLayerUnit`) | nur Terrain |
| 18 + n | `uLayerNorm[n]` — Terrain-Layer-Normalen | nur Terrain |
| 8–11 | `uPaintTex[0..3]` — Mesh-Paint-Slots | nur bemalte Meshes |
| 13 | `uMoistTex` — Feuchte aus dem feinsten Fern-Terrain-Ring (Wiese) | nur Terrain, roh gebunden in `main.cpp` |
| 14, 15, 5, 6, 8–11 | die Texturen eines eigenen Material-Shaders, in der Reihenfolge ihrer Deklaration (`customshader::kSurfaceTextureUnits`, [custom-shaders.md](custom-shaders.md)) | Materialien mit eigenem Shader (ein eigenes Programm: kollidiert nicht mit Terrain-Layern; auf einem bemalten Mesh überschreiben die Paint-Slots 8–11) |

Frei sind nur noch **14 und 15** (übrig, seit die Punktlicht-Schatten ein Array auf
12 sind). 27 hat der Renderer (`kSceneCopyUnit`), 28 das Occlusion Culling während
seines einen Draws, 29 und 31 Bergschatten und Wolken, 30 seit 2026-11-26 die
Reichweiten des Light-Grids.

Wer eine Unit belegt, gehört in diese Tabelle — auch mit einem rohen
`bindTexture` außerhalb eines Materials. Die Feuchte lag bis 2026-11-26 unnotiert
auf 30; die Light-Grid-Reichweite (`sampler3D`) kam auf dieselbe Unit, und weil
der Wert von `uMoistTex` in jeden folgenden Draw des gemeinsamen Programms leckt
(Abschnitt 2), verwarf GL ab dem ersten Terrain-Draw **jeden** Lit-Draw
(`GL_INVALID_OPERATION`, zwei Sampler-Typen auf einer Unit). Zu sehen war nur der
abgesenkte Fern-Terrain: eine Grube mit senkrechten Wänden um das Auge.

### Warum die Terrain-Layer eine Lücke haben

`terrainLayerUnit(n)` ist **nicht** `3 + n`, sondern 3, 4, 5, 6, 8, 9 — Unit 7
wird übersprungen, weil dort das Cascade-Array liegt. Bis 2026-08-29 band der
Code stumpf durch, und der fünfte **texturierte** Layer landete auf 7: ein
`sampler2D` über einem `sampler2DArray`, ohne Fehlermeldung, mit dem Ergebnis,
dass der Boden entweder seine Schatten oder diesen Layer verliert — je nachdem,
was der Treiber daraus macht. Fünf texturierte Layer hatte nie jemand, deshalb
lag es lange da. `Renderer.hpp` beschrieb die Belegung die ganze Zeit mit der
Lücke („3-6, 8-11"); nur die Bindung hielt sich nicht daran.

Die Lücke hängt jetzt per `static_assert` an `Renderer::kShadowMapUnit`: wandert
die Konstante, bricht der Build, statt dass sich das hier still wieder öffnet.
Ein zweiter prüft, dass die Layer-Normalmaps (18 + n) nicht in das Light-Grid ab
24 hineinwachsen — mit sechs Layern enden sie auf 23, also **exakt** an der
Kante.

---

## 2. Uniforms lecken zwischen Draws

Alle Objekt-Materialien teilen sich **ein** Shader-Programm. Ein `Material` lädt
nur die Uniforms hoch, die es selbst gesetzt hat — alles andere behält den Wert,
den der **vorige Draw** hineingeschrieben hat.

Das Beispiel steht im Code (`main.cpp`, gpuMats-Schleife): `uWindowGrid` wird
**in beiden Zweigen** geschrieben — „a material that leaves it alone inherits the
last building's facade". Ein Material, das den Aus-Fall wegließe, bekäme die
Fensterreihen des zuletzt gezeichneten Hauses auf die eigene Wand. Nichts daran
sieht falsch aus, bis jemand die Zeichenreihenfolge ändert.

**Regel: Wer eine Uniform *lesen* lässt, muss sie auf jedem Material schreiben —
auch den Aus-Fall.** Nicht „nur wenn an", sondern beide Zweige.

Der Renderer nimmt einem einen kleinen, festen Satz ab. Diese haben vor jedem
`material->apply()` einen definierten Grundwert (`Renderer.cpp`, ~Zeile 437):

`uReflectivity`, `uAlpha`, `uGlass`, `uHasNormalMap`, `uAlphaCutout`,
`uRoadFade`, `uRainRings`, `uHasWetMap`, `uWetReflect`, `uEmission`,
`uEmissionStrength`, `uHasEmissionMap`, `uEmissionUVScale`, `uWindowGrid`.

**Alles andere ist Sache des Materials.** Eine neue Uniform gehört in diese Liste
*oder* in jedes Material, das das Programm benutzt — nicht dazwischen.

---

## 3. Undo: `push` oder `pushApplied`

`History::push` ruft das `redo()` des Kommandos auf. Das ist genau richtig, wenn
das Kommando *die Änderung ist* (`AddEntityCmd`, `DeleteEntitiesCmd`). Es ist
falsch für die andere Hälfte der Aufrufstellen: die, die erst am Objekt arbeiten
und danach einen Vorher/Nachher-Schnappschuss zum Rückgängigmachen abgeben.

Für die weist `redo()` den „Nachher"-Schnappschuss über eine Entity, die bereits
in diesem Zustand ist. Das kostet eine Tiefkopie jeder Komponente — und weil
Zuweisen einer `ComponentList` die alten Komponenten zerstört und neue klont,
**ist danach jeder Zeiger in diese Entity tot.**

```cpp
MeshComponent* mc = e.components.get<MeshComponent>();
// ... in-place ändern ...
history.push(std::make_unique<ModifyEntityCmd>(before, e), document);
mc->mesh.faces[i];   // <-- Use-after-free, sieht völlig harmlos aus
```

**Regel:** Änderung schon im Dokument → `pushApplied`. Kommando *ist* die
Änderung → `push`. (`Command.hpp`)

Zwei Folgeregeln, die daraus fallen:

- **Panels fassen das Dokument nicht an.** Ein Panel meldet, was es will; der
  Host wendet es an, *nachdem* `drawPanel` zurück ist. Sonst zeichnet das Panel
  den Rest seines Frames aus freigegebenem Speicher. Siehe
  `MeshPaintPanel::SlotEdit`.
- **Der Undo-Push ist das Letzte im Block**, nie in der Mitte.

Wo `redo()` mehr tut als zuweisen, bleibt `push` richtig: `RoadShapeCmd::redo`
ruft `setShape`, und das setzt `needsBuild` und regeneriert Seitenobjekte, Stadt
und Decals. Gilt genauso für Spline und UI-Overlay.

---

## 4. `rotation` ist keine Blickrichtung

`Entity.rotation` ist ein Euler-Tripel, das als **Rz · Ry · Rx** komponiert wird.
Roll dreht also um die **Welt-Z-Achse**, nicht um die Nase des Objekts.

Für alles, was rollt, ist das Tripel nur noch „was zufällig die gewünschte Lage
ergibt". `rotation.y` ist dann **nicht** die Blickrichtung: ein Gleiter, der mit
22° Querlage nach Osten fliegt, speichert `y = 68`.

- Lage aus Gier/Nick/Roll bauen: `attitudeEuler()`
- Blickrichtung aus einem Tripel lesen: `sceneHeading()`

Beide in `SandboxMath.hpp`, wo auch steht, was schiefgeht, wenn man es von Hand
macht — und warum das Auto davon nie betroffen war und die Gleiter schon.

---

## 5. Bytes kommen aus `vfs`

Der Editor liest von der Platte, ein **exportiertes** Spiel aus einem
verschlüsselten `.fpak` neben der exe. `fitzel::vfs::read()` ist die eine Stelle,
die den Unterschied kennt.

**Ein neuer Ladepfad, der `ifstream` oder `fopen` direkt benutzt, funktioniert im
Editor tadellos und findet im Export nichts.** Genau deshalb fällt es nicht beim
Entwickeln auf, sondern beim Ausliefern.

Siehe `engine/include/fitzel/asset/Vfs.hpp`.

---

## 6. Parallele Arrays halten sich gegenseitig

`EditMesh::verts` und `EditMesh::paint` sind **eine** Sache in zwei Arrays: eine
Ecke und ihre Malgewichte. Jede Operation, die eine Ecke hinzufügt oder entfernt,
muss beide bewegen — `extrude`, `subdivide`, `deleteFace`. Alles, was Ecken nur
*verschiebt*, darf sie in Ruhe lassen.

Läuft es auseinander, zeichnet das Mesh weiterhin einwandfrei und die Farbe
taucht ein paar Striche später auf den falschen Faces auf, lange nach der
Operation, die es verursacht hat. Deshalb geht jedes Wachsen durch `addVert()`
und deshalb misst `meshpaintcheck` genau das.

---

## 7. Ein Softbody trägt seine eigenen Halbmaße nach

`scenesubmit::submit` **skaliert** ein modelliertes Mesh auf die Halbmaße seiner
Entity: `scale = (half * 2) / meshBounds`. Für einen Softbody, dessen Mesh sich
jeden Frame verformt, heißt das: bleibt `half` stehen, wird jede Delle auf dem
Weg zum Bildschirm wieder herausgerechnet — das Objekt simuliert einwandfrei und
sieht **starr** aus.

Deshalb setzt `SoftBodySystem::sync` `half` in jedem Frame auf die Bounds der
simulierten Vertices, mit demselben Klemmwert (`1e-4`), den der Renderer
benutzt: nur dann ist der Faktor exakt 1 und die Verformung kommt 1:1 an. Ein
zweiter Klemmwert an einer der beiden Stellen ist ein langsamer, atmender
Skalierungsfehler, den niemand als solchen erkennt.

`softcheck` misst genau diesen Faktor mit — ohne Fenster, allein aus `half` und
den Mesh-Bounds.

---

## 8. Das Vorzeichen der Lampen-Reichweite ist ihr Abfall

Ein Licht fällt klassisch mit `(1 - d/r)²` ab oder physikalisch mit dem
umgekehrten Quadrat (`LightComponent::falloff`, `PointLight/SpotLight::
inverseSquare`). Auf der C++-Seite ist das ein Flag — **an die Shader geht es als
Vorzeichen der Reichweite**: `uPointRange`/`uSpotRange` negativ heißt
umgekehrtes Quadrat (`Renderer.cpp`), damit WebGL kein Uniform mehr kostet.
`gputrace.comp` bekommt es in `cone.z`.

Wer eine dieser Reichweiten neu liest, muss `abs()` nehmen bzw. `lampFalloff`
benutzen — ein `max(range, 1e-3)` auf dem Rohwert macht aus jeder Blender-Lampe
stillschweigend eine mit 1 mm Reichweite. Die eine Formel steht dreimal:
`lampFalloff` in `lit.frag`, in `gputrace.comp` und in `PathTrace.hpp`
(Pfadtracer und Bake). `pathcheck` misst den physikalischen Abfall gegen den
Rechenwert, `gpucheck` (Frame `lampsq`) CPU- gegen GPU-Tracer.

---

## Was hier hineingehört

Eine Regel gehört auf diese Seite, wenn beides zutrifft:

- Sie gilt **zwischen** Dateien — wer sie bricht, liest die erklärende Datei nicht.
- Ihr Bruch ist **still** — kein Absturz, keine Meldung, nur ein Effekt, der
  ausbleibt oder woanders auftaucht.

Alles andere gehört als Kommentar an die Stelle, an der es gilt. Diese Seite lebt
nur, solange sie kurz genug bleibt, um gelesen zu werden.

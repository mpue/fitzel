# Fitzel — den Editor bedienen

Wie man im Editor arbeitet: Bildschirm, Kamera, Auswahl, Verschieben, Objekte anlegen,
Hierarchy und Inspector, der Modelling-Modus, Play, Projekte, Szenen und Export.
Was die einzelnen Funktionen können, steht in [FEATURES.md](FEATURES.md) und in der
README. Menüs und Knöpfe heißen im Editor englisch und sind hier genau so geschrieben.
Alle Panels liegen im Menü *View*: Schreibt ein Handbuch *Assets → Scripts* oder
*Construct > Roads*, ist *View > Assets > Scripts* bzw. *View > Construct > Roads* gemeint.

## Auf einen Blick

- Kamera: rechte Maustaste halten = umsehen, dabei W A S D fliegen, Q/E runter/hoch;
  mittlere Maustaste ziehen = verschieben (Pan); Mausrad = heranfahren, Strg+Rad = Brennweite.
  F = Auswahl ins Bild holen. Num 1/3/7 = vorne/rechts/oben (mit Strg: hinten/links/unten),
  Num 5 = orthografisch; die Zifferntasten oben gehen auch.
- Auswahl: Linksklick im Viewport oder in der Hierarchy; Strg+Klick nimmt dazu/weg,
  Strg+Ziehen im Viewport = Rahmen. Esc = Werkzeug weg, zweites Esc = Auswahl weg.
- Gizmo: Q verschieben, W drehen, E skalieren, X Welt/Lokal; Strg beim Ziehen = in Schritten.
- Anlegen: Formen-Knöpfe in der Toolbar, Rechtsklick (oder Shift+A) im Viewport = Add-Menü,
  Rechtsklick in der Hierarchy = Add child. Shift+Rechtsklick setzt den 3D-Cursor, Shift+S = Snap-Menü.
- Entf = löschen, Strg+J = Meshes vereinen, Strg+Z / Strg+Y = Rückgängig/Wiederholen,
  Strg+S = Projekt speichern.
- Tab = Modelling-Modus (Ecken/Kanten/Flächen, Blender-Tasten).
- Play/Stop oben rechts in der Menüleiste; Esc beendet Play. Shift+F = zu Fuß gehen,
  V = Fahrzeug fahren, G = Gleiter fliegen, B = Boot steuern.
- Panels: alle im Menü View, nach Aufgabe gruppiert (World, Planting, Construct, Objects,
  Assets, Presentation, Inspect). Strg+Leertaste = Bereich auf ganzen Bildschirm.

## Der Bildschirm

Oben die **Menüleiste**: *File*, *Scene*, *Edit*, *View*, *Help* und rechts daneben
**|> Play** (im Spiel **[ Stop ]**). Darunter die **Toolbar** mit Speichern, Select/Create,
den Grundformen, Terrain, Kamera-Knöpfen, den Gizmo-Modi und den häufigsten Werkzeug-Panels.

Die Fläche darunter ist in **Bereiche** (Areas) geteilt, wie in Blender. Standard:
links die **Hierarchy** (alle Objekte der Szene als Baum), in der Mitte der **3D-Viewport**
(Fenster *Scene*), rechts der **Inspector** über einem Werkzeugbereich. Jeder Bereich hat
oben eine schmale Kopfzeile: ein Aufklappmenü wählt, welches Panel er zeigt, Knöpfe teilen
ihn nebeneinander oder übereinander und fügen ihn wieder zusammen. **Strg+Leertaste** gibt
dem Bereich unter der Maus den ganzen Bildschirm und wieder zurück.

*View > Reset layout* stellt die Standardaufteilung wieder her, *View > Close all panels*
schließt alle Werkzeug-Panels. *View > Interface* stellt Schriftgröße und Schriftart ein.
Bis zu vier 3D-Viewports gleichzeitig: *View > General > 3D viewport 2/3/4*.

## Die Kamera im Viewport

| Eingabe | Wirkung |
|---|---|
| rechte Maustaste halten + Maus | umsehen |
| rechte Maustaste halten + W A S D | vor, zurück, links, rechts fliegen |
| rechte Maustaste halten + E / Q | hoch / runter |
| mittlere Maustaste ziehen | Ansicht verschieben (Pan): was man greift, bleibt unter dem Zeiger |
| Mausrad | heranfahren / zurückfahren (Dolly) |
| Strg + Mausrad | Brennweite (Field of View) enger/weiter |
| F | die Auswahl ins Bild holen (Frame) |
| Num 1 / Strg+Num 1 | Ansicht von vorne / hinten |
| Num 3 / Strg+Num 3 | von rechts / links |
| Num 7 / Strg+Num 7 | von oben / unten |
| Num 5 | perspektivisch ↔ orthografisch |

Ohne Ziffernblock gehen die Zifferntasten der oberen Reihe genauso. Dieselben Ansichten
stehen im Menü *View > Viewpoint* — dafür muss man nichts gedrückt halten.
W/A/S/D/Q/E fliegen nur, solange die rechte Maustaste gehalten wird; sonst sind Q/W/E die
Gizmo-Tasten.

## Auswählen

- **Linksklick** auf ein Objekt im Viewport wählt es aus. Liegen mehrere übereinander,
  wählt ein weiterer Klick an derselben Stelle das nächste.
- **Strg+Klick** nimmt ein Objekt zur Auswahl dazu oder wieder heraus;
  **Strg+Ziehen** zieht einen Rahmen und nimmt alles darin dazu.
- Objekte ohne eigenes Mesh — Lichter, Kameras, Audio-Quellen, Sound- und Reverb-Zonen,
  Synth, Player start, Trigger, Spawner, Skripte, Partikel, Checkpoints, Empties — zeigen
  im Viewport ein **Icon**, das sagt, was sie sind (eine Glühbirne in der Farbe des Lichts,
  eine Filmkamera, ein Lautsprecher …), mit dem Namen daneben, solange sie nah sind. Ein
  Klick auf das Icon wählt das Objekt, auch wenn es hinter etwas steht; ein zweiter Klick
  wählt, was dahinter liegt. Die Kamera, mit der Play startet, trägt ein grünes ▶.
  Wie groß sie sind, stellt *View > Interface > Object icons* ein (50–250 %).
  *View > Objects > Object icons* blendet sie aus — dann tragen Lichter wieder ihren
  leuchtenden Würfel.
- In der **Hierarchy**: Klick wählt, Strg+Klick nimmt dazu/weg.
- **Esc** legt zuerst das Transform-Werkzeug weg, ein zweites Esc hebt die Auswahl auf.
- Was ausgewählt ist, zeigt der Inspector; bei mehreren das zuletzt angeklickte.

## Verschieben, Drehen, Skalieren (Gizmo)

Am ausgewählten Objekt sitzt das **Gizmo**. Man zieht an seinen Pfeilen, Ringen oder Würfeln.

| Taste | Gizmo |
|---|---|
| Q | Move — verschieben (Strg: am Raster einrasten) |
| W | Rotate — drehen (Strg: in Schritten) |
| E | Scale — skalieren (Strg: in Schritten) |
| X | Welt- oder Objekt-Achsen (World/Local) |

Dieselben Modi sind Knöpfe in der Toolbar. Genaue Zahlen tippt man im **Inspector** ein
(Position, Rotation, Scale). Skalieren mit dem Gizmo nimmt Kinder in der Hierarchie mit.
*View > Objects > Grid* schaltet das Konstruktionsraster, *View > Objects > 3D cursor*
den 3D-Cursor ein.

### Den 3D-Cursor setzen

Der 3D-Cursor ist ein Punkt in der Szene, an dem neue Objekte erscheinen.
**Shift+Rechtsklick** im Viewport setzt den Cursor dorthin, wo man klickt (auf den Boden
oder ein Objekt). **Shift+S** öffnet das Snap-Menü: *Cursor to World Origin*,
*Cursor to Grid*, *Cursor to Terrain*, *Cursor to Selection* setzen den Cursor;
*Selection to Cursor* und *Selection to Grid* bewegen die Auswahl dorthin.
Genaue Koordinaten tippt man im Panel *3D cursor* (*View > Objects > 3D cursor*) ein.

## Objekte anlegen

- **Toolbar, Grundformen:** Box, Ramp, Cylinder, Sphere, Plane, Light, Empty. Im Modus
  *Select* legt ein Klick auf den Knopf die Form sofort am 3D-Cursor (oder vor der Kamera) an.
  Im Modus *Create* wählt der Knopf nur die Form, und jeder Klick auf freien Boden im
  Viewport setzt eine. Esc geht zurück zu *Select*.
- **Terrain:** der Terrain-Knopf der Toolbar legt den Boden an (eine Szene hat einen).
- **Add-Menü:** Rechtsklick (ohne Ziehen) oder **Shift+A** im Viewport öffnet es an der
  Mauszeiger-Stelle. Es hat Gruppen und ein Suchfeld: *Shapes*, *Lights* (Point, Spot …),
  *Cameras* (Camera, Main camera, Follow camera, Camera switcher …), *Gameplay*
  (Player start, Trigger, Scene trigger, Spawner, Collectible, Door, Door opener, Lift, Mover,
  Moving platform, Turntable, Seesaw, Script), *Physics* (Physics box/ball, Static collider, Floating box, Wave maker),
  *Audio* (Audio source, Sound zone, Reverb zone, Synth, Song player), *Effects* (Particles,
  Volumetric fog, Decal), *Racing* (Start / finish, Checkpoint, Grid position, Boost pad),
  *World* (Terrain …). Ein *Decal* landet auf der Fläche des Objekts unter dem Zeiger (auch
  einer Wand, einer Tasse), zu ihr gedreht; alles andere steht auf dem Boden.
- **Kameras:** *Camera from view* (**Strg+Alt+C**) stellt eine Kamera dorthin, wo man gerade
  steht; *Align to view* (**Strg+Alt+0**) bewegt die ausgewählte Kamera (oder ein Objekt)
  dorthin. Beide auch als Toolbar-Knöpfe.
- **Modelle:** aus dem Panel *Assets* in den Viewport ziehen — sie landen auf dem Boden.
  Eine Textur auf ein Objekt gezogen gibt ihm ein neues Material mit dieser Textur.
- **Prefabs:** im Panel *Prefabs* eins wählen und *Add* (oder Rechtsklick > *Add to scene*).
- Eigene Dateien (Modelle, Texturen, Sounds) holt *File > Import Assets...* ins Projekt.

### Bewegte Plattformen, Lifts und Drehscheiben

- *Moving platform* (Add-Menü, *Gameplay*) ist ein Boden mit **Mover** und statischer
  **Physics**: Er fährt im Play von seinem Platz um *Offset* und zurück und nimmt mit, was
  darauf steht. *Duration* ist die Zeit für hin und zurück, *Pause* die Wartezeit an jedem
  Ende (ein Lift, der an den Stockwerken hält; ein Stempel zwischen zwei Stößen), *Start
  phase* (0 bis 1) verschiebt den Takt, damit mehrere nacheinander arbeiten.
- *Turntable* ist eine Scheibe mit **Spinner**: Sie dreht sich mit *Speed* Grad pro Sekunde
  um ihre *Axis*. Ein Spinner mit *Rock* über 0 wippt stattdessen hin und her (*Seesaw*).
  Um einen anderen Punkt drehen: das Objekt unter ein Empty an diesem Punkt hängen und
  dem Empty den Spinner geben.
- Ohne Physics-Komponente bewegt sich nur das Bild. Kinder mit eigener statischer Physics
  bewegen sich als Kollider mit (Kehrarme, Geländer auf einer Plattform).

### Ein Schiff auf dem Meer, auf dessen Deck man steht

Das Schiff (das leere Model-Objekt, unter dem die Teile des Modells hängen) bekommt
*Add Component > Buoyancy* und eine **statische** *Physics* (Dynamic aus). Buoyancy ohne
dynamische Physics heißt: Es wird nicht geworfen, es **reitet die Wellen** -- hebt sich,
stampft und rollt mit dem Wasser unter seiner Wasserlinie, gemächlich wie ein großes
Schiff, und alles darauf fährt mit, auch die Spielfigur. Die statische Physics am
Modell-Objekt lässt jedes Teil als seine eigenen Dreiecke kollidieren: Man läuft auf dem
Deck, wie es gezeichnet ist. Das Schiff im Editor so hinstellen, wie es bei ruhiger See
im Wasser liegt (Wasserlinie auf Höhe des Wasserspiegels) -- die Wellen kommen im Play
dazu. Damit man an Deck beginnt: einen *Player start* (Add-Menü, *Gameplay*) als Kind des
Schiffs auf das Deck setzen. Ein Floß oder eine Kiste, die herumgeworfen werden sollen,
bekommen dagegen eine *dynamische* Physics zur Buoyancy.

### Segel und Flaggen im Wind flattern lassen

Das Teil des Modells auswählen, das Segeltuch ist (alle Segel in einem Teil sind in
Ordnung), *Add Component > Sail*. Im Play hält jedes Tuchstück dort fest, wo es eine Rah,
einen Mast, ein Stag oder ein Tau berührt; der Bauch atmet mit den Böen, und Wellen laufen
zur freien Kante -- stärker und schneller, je mehr Wind weht (über dem Meer der Wind aus
dem Wasser-Panel, an Land der Wind der Bäume). **Billow** ist, wie weit der Bauch atmet,
**Flutter**, wie weit die freien Kanten schlagen (beides in Metern bei frischem Sturm).
Segel kollidieren nicht. Weil man Segel von beiden Seiten sieht: im Panel *Materials* beim
Segelmaterial *Double sided* einschalten, sonst sind sie von hinten unsichtbar.

## Hierarchy

Der Baum aller Objekte. Ziehen und Fallenlassen auf ein anderes Objekt macht es zum Kind
(es bewegt sich dann mit), auf freie Fläche im Baum wieder zur Wurzel.
**F2** oder Doppelklick benennt um. **Rechtsklick auf eine Zeile:** *Rename*, *Duplicate*,
*Save as Prefab...*, *Unpack Prefab*, *Create Empty Parent*, *Create Empty Child*,
*Add child* (das ganze Add-Menü unter diesem Objekt), *Delete*; bei Kameras zusätzlich
*Set as Main Camera* und *Align to view*, bei Fahrzeugen *Add headlights*.
Rechtsklick auf freie Fläche: das Add-Menü für ein neues Objekt an der Wurzel.

## Inspector

Zeigt das ausgewählte Objekt: Name, aktiv, Transform (Position, Rotation, Scale), Material
und seine **Komponenten** — jede aufklappbar, mit ihren Eigenschaften. **Add Component**
unten fügt eine hinzu (Script, Physics, Audio Source, Particles, Vehicle …); der Knopf
*Remove this component* in ihrer Kopfzeile entfernt sie wieder.

Alle Zahlenfelder kann man ziehen oder per Doppelklick eintippen — für ruhige Arbeit ohne
präzises Ziehen ist Eintippen immer möglich.

### Ein Skript an ein Objekt hängen

1. Das Objekt auswählen (Viewport oder Hierarchy).
2. Im Inspector **Add Component > Script** wählen.
3. In der Script-Komponente aus der Liste die Skriptdatei wählen — dort stehen alle
   `.lua`- (und `.cs`-)Dateien aus dem Ordner `scripts/` des Projekts. *Edit* öffnet sie im
   Skript-Editor.
4. Die Parameter des Skripts (seine globalen Variablen oben in der Datei) erscheinen darunter
   unter *Script parameters* und lassen sich pro Objekt einstellen.
5. **Play** drücken: Das Skript läuft. Fehler zeigt die Komponente rot und das Panel *Log*.

Ein neues Skript schreibt man im Panel *Scripts* (*View > Assets > Scripts*); der Assistent
kann eins schreiben und anhängen (`write_script`, `attach_script`).

### Sounds eines Skripts ändern

Ist ein Skript-Parameter ein Sound (seine Vorgabe ist eine Datei wie `"kristall.wav"`), zeigt
die Script-Karte statt eines Textfelds die **Sound-Auswahl** über die Dateien in `sounds/`,
daneben **Preview** zum Anhören. Preview spielt mit den Parametern gleichen Namens:
zu `GemSound` gehören `GemVolume` (Lautstärke) und `GemPitch` (Tonhöhe, 1 = unverändert,
2 = eine Oktave höher). Eine neue Sounddatei in `sounds/` legen, dann steht sie in der Liste.

### Haare, Schmuck oder Brust einer Figur nachschwingen lassen

Die animierte Figur auswählen, *Add Component > Spring Bones*. Unter **Bones** die Namen
der Knochen eintragen, die schwingen sollen, mit Komma getrennt (zum Beispiel
`lPectoral, rPectoral` bei einer Daz-Figur, oder die Knochen eines Zopfs) -- so, wie sie
im Modell heißen (in Blender: die Knochen der Armature). **Frequency** (Hz) macht
die Feder straffer (höher) oder weicher (niedriger), **Damping** lässt sie schneller
ausschwingen (1 = gar kein Nachwippen), **Amount** ist die Stärke (0 = aus, 2 = doppelt),
**Max angle** der größte Ausschlag. Zu sehen ist es im Play, wenn sich die Figur dreht
oder geht.

## Verhalten zusammenklicken (Behaviour)

Was ein Objekt im Spiel **tut**, lässt sich zeichnen statt schreiben: *View > Presentation >
Behaviour*, dann das Objekt auswählen. Hat es noch kein Verhalten, bietet das Fenster
*Empty behaviour* und sechs Vorlagen an (drehen, auf und ab schweben, dem Spieler folgen,
patrouillieren, anklicken zum Einsammeln, blinken, wenn der Spieler nah ist). Im Inspector
steht danach die Komponente **Behaviour** mit *Edit behaviour...*.

- **Knoten:** links in der Liste anklicken, Rechtsklick auf die leere Fläche oder *Add node*.
  Rot sind **Ereignisse** (On Start, On Update, Every, On Key, On Click, Player Near,
  On Message), grau der **Ablauf** (Branch, Sequence, Delay, Do Once, Flip Flop, Gate,
  Chance, Repeat, Cooldown), blau die **Aktionen** (bewegen, drehen, ansehen, hinlaufen,
  zeigen/verstecken, färben, Prefab erzeugen, Sound, Punkte, Text, schubsen,
  Animation-Graph-Trigger, Nachricht senden, Variable setzen …), grün die **Werte**
  (Positionen, Abstand, Rechnen, Vergleichen, Zufall, Welle, Variablen).
- **Verdrahten:** von Pin zu Pin ziehen – oder einen Pin anklicken, dann den anderen. Weiße
  Dreiecke sagen, was als Nächstes passiert; farbige Punkte bringen einen Wert. Ein Draht,
  der auf leerer Fläche losgelassen wird, öffnet das Menü mit den passenden Knoten, und der
  neue Knoten kommt gleich verdrahtet. Rechtsklick auf einen Pin nimmt seinen Draht heraus.
  Ohne Zielen geht es auch: unten in den Einstellungen des Knotens gibt es zu jedem Eingang
  *wire from…* und zu jedem weißen Ausgang eine Liste, wohin er führt.
- **Werte:** unverdrahtete Eingänge tippt man unten in den Einstellungen ein; ein Objekt
  wählt man aus der Liste der Szene (*Self* = das Objekt selbst).
- **Variablen** (links) merkt sich das Verhalten von Bild zu Bild – Zahl, Ja/Nein, Text
  oder Vektor –, gelesen mit *Get Variable*, gesetzt mit *Set Variable* / *Add To Variable*.
- *Lay out* ordnet alles nach dem Ablauf, *Fit* zeigt den ganzen Graphen, Entf löscht den
  gewählten Knoten, Mausrad zoomt, Ziehen auf der Fläche verschiebt sie.
- *Copy* / *Paste* gibt einem anderen Objekt dasselbe Verhalten. Jede Änderung ist ein
  Schritt für Strg+Z.

Im **Play** leuchtet jeder Knoten auf, wenn er gerade gelaufen ist, und links stehen die
Werte der Variablen – so sieht man, wo ein Verhalten hängt. Ändern lässt sich der Graph
erst wieder nach Stop. *Show Lua* zeigt, als welches Lua-Skript der Graph läuft; wer weiter
von Hand schreiben will, kopiert es in ein eigenes Skript.

## Bearbeiten, Rückgängig, Speichern

- **Strg+Z** / **Strg+Y** (oder Strg+Shift+Z): Rückgängig / Wiederholen, auch über *Edit*.
  Jede Änderung an der Szene ist ein Schritt.
- **Entf**: löscht die Auswahl (nicht, solange ein Textfeld aktiv ist).
- *Edit > Duplicate*, *Edit > Delete*, *Edit > Join meshes* (**Strg+J**: ausgewählte Meshes
  werden ein Mesh), *Edit > Save as Prefab...*, *Edit > Clear objects* (alles außer der Sonne).
- **Strg+S** speichert das Projekt (wie *File > Save Project* und der erste Toolbar-Knopf);
  nicht während Play. Stürzt der Editor ab, bietet er beim nächsten Start die automatische
  Sicherung zum Wiederherstellen an.

## Der Modelling-Modus (Tab)

**Tab** im Viewport bei einem ausgewählten Mesh oder einer Grundform schaltet in den
Modelling-Modus (wie Blenders Edit Mode); eine Grundform wird dabei zum editierbaren Mesh.
Das Panel *Modeling* (*View > Objects > Modeling*) hat jede Operation auch als Knopf mit
Zahlenfeld. Im Modus gelten Blenders Tasten:

| Taste | Wirkung |
|---|---|
| 1 / 2 / 3 | Ecken / Kanten / Flächen wählen |
| Klick, Shift+Klick, Ziehen | wählen, dazu/weg, Rahmen; Alt+Klick = Ring (Loop) |
| A, Alt+A, Strg+I | alles, nichts, umkehren; L / Strg+L = verbundene |
| G / R / S | mit der Maus verschieben / drehen / skalieren; X Y Z sperrt eine Achse, eine Zahl tippen, Enter bestätigt, Esc bricht ab |
| E, I, Strg+B | Extrudieren, Inset, Fase (Mausrad: Segmente) |
| Strg+R | Loop Cut |
| Shift+D | duplizieren und verschieben |
| F, J | Fläche füllen, verbinden |
| M, X/Entf, Alt+N | Zusammenführen-, Löschen-, Normalen-Menü; Shift+N Normalen nach außen |
| Strg+E, Strg+Alt+E | gewählte Kanten als UV-Naht markieren / Naht lösen (rot gezeichnet) |
| Num . | Gewähltes ins Bild |

Tab verlässt den Modus wieder; dann gelten die normalen Editor-Tasten.
Beispiel ohne Ziehen: `G Z 0.5 Enter` hebt die Auswahl um genau einen halben Meter.

## Der UV-Editor

*View > Objects > UV editor* – wie Blenders UV-Editor, für Meshes, die in fitzel
bearbeitbar sind (importierte Modelle behalten die UVs ihres Autors). Die Textur der Fläche
liegt im Hintergrund (ohne Textur ein Raster), darüber die Flächen, die im Modelling-Modus
im Flächenmodus gewählt sind – alle, solange keine gewählt ist oder *View > All faces* an ist.
Mausrad zoomt, mittlere Maustaste verschiebt, Home zeigt alles, F die Auswahl.

| Taste | Wirkung |
|---|---|
| 1 / 2 / 3 / 4 | Ecken / Kanten / Flächen / ganze Inseln wählen |
| Klick, Shift+Klick | wählen, dazu/weg (oder *Add* an: ohne Shift) |
| B | Rahmen: eine Ecke klicken, dann die andere (Shift dazu, Strg weg); Ziehen geht auch |
| A, Alt+A, Strg+I | alles, nichts, umkehren; L Insel unter dem Zeiger, Strg+L verbundene |
| G / R / S | verschieben / drehen / skalieren: der Zeiger führt, Klick oder Enter setzt, Rechtsklick oder Esc bricht ab; X / Y sperrt eine Achse, Strg rastet (Texel, 5°, 0,1), eine Zahl tippen ist exakt |
| U | Unwrap-Menü |
| M | Gewähltes in seiner Mitte zusammenführen |
| P, Alt+P | anheften (bleibt beim nächsten Unwrap, wo es ist) / lösen |
| Strg+Z, Strg+Y | rückgängig / wiederholen |

*Sticky* (an): Ecken, die an derselben Stelle an derselben Mesh-Ecke hängen, gehen mit –
eine Insel bleibt ganz. Aus: nur das Gewählte bewegt sich, so löst man eine Fläche heraus.
Unter der Fläche stehen U und V der Auswahl zum Schritt-für-Schritt-Verschieben (ein Schritt =
ein Texel), dazu ±90°, Spiegeln und Anheften als Knöpfe.

Menü *UV*:
- **Unwrap**: schneidet das Mesh an den Nähten auf und wickelt es winkeltreu ab (konform, wie
  Blenders „Conformal“). Angeheftete Ecken halten die Teile, wo sie sind; die anderen werden
  in Metern gemessen und in die Kachel gepackt. Ein geschlossenes Teil ohne Naht (ein ganzer
  Kasten) meldet das – erst Nähte setzen.
- **Smart UV Project**: ohne Nähte; Flächen, die in dieselbe Richtung zeigen (Winkelgrenze),
  werden je eine Insel. **Cube / Cylinder / Sphere Projection**, **Project in metres** (die
  Textur in Metern entlang einer Achse – eine Ziegelreihe über alle Wände), **Reset** (jede
  Fläche füllt die Kachel).
- **Seams from islands**, **Seams from sharp edges** (Kanten schärfer als der Winkel),
  **Clear seams**.
- **Pack Islands** (Rand, drehen), **Average Islands Scale** (gleiche Texturdichte),
  **Mirror U/V**, **Rotate ±90**, **Align U/V**, **Merge at Center / by Distance**, **Snap to
  Pixels**, **Pin / Unpin**.

Die Operationen wirken auf die Flächen, die im UV-Editor ganz gewählt sind – sonst auf alle
gezeigten. *View > Stretch* färbt die Flächen nach Texturdichte (blau weniger, rot mehr
als der Durchschnitt). Nähte setzt man im Modelling-Modus im Kantenmodus (*Mark seam* /
*Clear seam*, Strg+E / Strg+Alt+E). Typischer Weg: Kanten wählen, Strg+E, im UV-Editor U >
Unwrap, dann Pack.

Extrudiert man eine abgewickelte Fläche (E, der Knopf, auch mehrere Flächen auf einmal),
werden die UVs der neuen Wände automatisch gesetzt: ihre Oberkante sitzt auf der Kante des
Deckels, und sie klappen im UV-Raum nach außen, so hoch, wie sie in Metern hoch sind – die
Textur läuft über die Kante weiter, in derselben Größe. Extrudiert man nochmal (ein Turm, eine
Treppe), rücken die älteren Wände um die neue Höhe nach außen, sodass die Textur vom Deckel
über alle Stufen durchgeht. Die Fläche drum herum bleibt, wo sie ist; nach innen gedrückt (ein
Fenster) klappt die Laibung genauso. Inset gibt dem Rand genau das Stück Textur, das er
bedeckt. Wände können dabei über andere Inseln reichen – für Kacheltexturen egal; braucht man
die Textur eindeutig, danach *Pack*.

## Einen Felsen erzeugen (Procedural)

*View > Objects > Procedural*, dann *New...* (oder die Kachel, solange nichts gewählt ist):
- **Boulder** – ein Findling. Auf der Seite *Parameters* bzw. der Inspector-Karte: *Size*
  (Meter vom Mittelpunkt), *Variant* (ein anderer Stein derselben Art), *Rock* (Granite,
  Sandstone, Limestone, Basalt, Slate), *Lichen*, *Moss*.
- **Rock pile** – Steine über eine Fläche gestreut, jeder anders geformt: *Stones*, *Patch
  width*, *Stone size*, *Variant*, *Rock*, *Moss*.

Der Graph dahinter ist ein Beispiel zum Umbauen: **Icosphere** (eine Kugel aus gleich großen
Dreiecken) → **Noise** (Beulen) → **Facets** (flache Bruchflächen, *Flat base* schneidet unten
eine Standfläche ab) → **Smooth** (abgeschliffen) → **Noise** (feine Körnung) → **Rock
texture** (die Textur). Die Knoten stehen im Add-Menü unter *Shapes*, *Deform* und *Look*.

### Wie Noise Punkte verschiebt

*Noise* schiebt jeden Punkt um ein Rauschen: entlang der Flächennormalen, nach oben (+Y)
oder in alle Richtungen. *Amplitude* ist, wie weit (in Metern, negativ nach innen), *Size*
wie weit die Beulen auseinander liegen. Arten: Perlin (Hügel), Ridged (scharfe Grate),
Billow (runde Buckel), Cells (Kopfsteinpflaster, Schuppen), Cracks (flach mit Rissen
dazwischen), Value (fleckig). *Octaves* legt feinere Schichten darüber, *Roughness*
(wie stark jede ist) und *Lacunarity* (wie viel feiner) steuern sie, *Warp* verbiegt das
Muster, damit es gewachsen statt gedruckt aussieht, *Offset* schiebt es durch den Raum.
Nach einem *Select points* bewegt Noise nur die gewählten Punkte; *Select points* kann mit
*By: Noise* auch selbst nach Rauschen wählen (*Above* ist die Schwelle, −1 bis 1) – etwa für
ein zweites Material in Flecken. Ecken an derselben Stelle (die Kanten eines Kastens)
bewegen sich immer gemeinsam; das Mesh reißt nicht auf. Auf einem *Grid* mit *Move: Up*
wird daraus Gelände.

### Wie die Felstextur entsteht

*Rock texture* gibt jeder Fläche eigene UVs (wie *Smart UV Project*) und malt Farbe, Normal-
und Roughness/AO-Map passend dazu – jedes Texel aus der Stelle am Felsen, an der es liegt.
Darum läuft das Muster über die Nähte weiter, und die Textur weiß, wie der Fels geformt ist:
Kanten abgerieben hell, Dreck und Schatten in den Mulden, Erde am Fuß, Flechten wo der
Himmel hinsieht, Moos oben und in Senken. Regler: *Rock*, *Tint*, *Grain* (Korngröße in
Metern), *Bumps* (Stärke der Normal-Map), *Layers*, *Cracks*, *Worn edges*, *Dirt*,
*Lichen*, *Moss*, *Texture size* (256–2048), *Seed*. Ans Ende des Graphen setzen (oder kurz
davor): ein späteres Subdivide oder Extrude verliert die UVs. Danach kopiert *Copy onto
points* den fertigen Stein mitsamt Textur.

Das Material dazu legt der Editor selbst an: „*Objektname* *Knotenname*“ in den Materials,
die Maps als PNG in `textures/procedural/` des Projekts (geschrieben, sobald man kurz nichts
ändert; beim Ziehen eines Reglers ändert sich der Fels sofort). Ohne gespeichertes Projekt
gibt es keinen Ordner dafür – erst speichern. Eine Kopie des Objekts teilt sich das
Material; wird eine der beiden geändert, bekommt sie ein eigenes. Ein Rock pile malt alle
Steine auf eine gemeinsame Textur (2048), ein Boulder auf 1024 – kleiner ist schneller.

## Aus einem Bild ein 3D-Objekt (Trace to SVG, SVG, Extrude)

Ein Logo, ein Schriftzug, eine Strichzeichnung als Körper – zum Hinstellen oder für den
3D-Druck. Drei Schritte, jeder für sich zu gebrauchen:

1. **Bild → SVG.** Das Bild im Bildeditor öffnen (PNG, JPG, AVIF, …), *Image > Trace to SVG*.
   Die gefundenen Umrisse liegen orange über dem Bild. *Shape is* sagt, was die Form ist:
   *Dark* (dunkel auf hell), *Light* (hell auf dunkel) oder *Opaque* (alles nicht
   Durchsichtige); vorgewählt ist, was weniger Fläche hat. *Threshold* verschiebt die
   Kante, *Ignore specks* lässt Krümel unter so vielen Pixeln weg (Staub, JPEG-Blöcke,
   ein blasses Wasserzeichen fällt meist schon unter die Schwelle), *Smoothness* ist, wie
   weit eine Kurve vom Umriss abweichen darf (mehr: glatter, weniger Punkte), *Corners*,
   ab welchem Knick eine Ecke spitz bleibt. Kanten mit Antialiasing landen auf
   Bruchteile eines Pixels genau, eckige Formen bekommen wieder echte Ecken. *Save SVG...*
   schreibt eine normale SVG-Datei (ein Pfad, Löcher als Löcher, für jedes Vektorprogramm).
2. **SVG → Kurven.** Im Procedural-Fenster liest der Knoten **SVG** (unter *Curves*) eine
   Datei des Projekts (*File*: die `.svg` des Projekts, oder *Browse...*). *Width* skaliert
   die Zeichnung auf so viele Meter Breite, *Detail* sagt, wie genau Bögen in Punkte
   aufgelöst werden, *Facing axis* legt sie flach (Y; von oben gesehen liest sie sich wie auf
   Papier) oder stellt sie aufrecht (X, Z). Ohne *Filled* wird jeder Umriss eine Kurve
   (Sweep läuft daran entlang, Extrude stellt sie als Wände auf); mit *Filled* werden die
   gefüllten Formen Flächen samt Löchern, nach der Füllregel der Datei. Nur gestrichelte
   bzw. nur mit Kontur gezeichnete Formen bleiben Kurven. Gelesen werden path, rect,
   circle, ellipse, line, polyline, polygon, Gruppen mit Transformationen, `<style>`-Klassen
   und `<use>`; Text und eingebettete Bilder nicht (in Inkscape vorher *Objekt in Pfad*).
3. **Kurven → Körper → Mesh.** *Extrude* zieht die gefüllten Flächen hoch und schließt die
   Rückseite: ein geschlossener Körper, Löcher gehen durch. *Bake to mesh* macht daraus ein
   gewöhnliches Mesh ohne Graph; zum Drucken *File > Export 3MF* mit dem Objekt gewählt.

Abkürzung: Im Trace-Dialog schreibt **Save and extrude** die SVG und stellt gleich ein
Objekt aus der Vorlage **Extruded SVG** (SVG gefüllt → Extrude) in die Szene; das
Procedural-Fenster geht darauf auf. Auf der Seite *Parameters* stehen *Width* und *Depth*.
Die Vorlage gibt es auch unter *New...*; ohne gewählte Datei zeigt sie einen Stern.

## Play

**|> Play** in der Menüleiste startet die Szene als Spiel: Skripte laufen, Physik läuft,
man steht am *Player start* (oder an der Kamera). **[ Stop ]** oder **Esc** beendet es und
stellt die Szene genau so wieder her, wie sie vor Play war — was im Spiel passiert, wird
nicht gespeichert. Im Play: F8 nimmt auf (Panel *Recorder*), F9 öffnet die Grafikeinstellungen.

Zum Ausprobieren auch im Editor:

| Taste | Wirkung |
|---|---|
| Shift+F | zu Fuß gehen (Ego-Sicht, Maus schaut) — nochmal: zurück |
| V | das nächstgelegene Fahrzeug fahren (W A S D, Leertaste bremst) — nochmal: aussteigen |
| G | den nächstgelegenen Gleiter fliegen — nochmal: aussteigen |
| B | Boot steuern bzw. aussteigen |
| C | beim Fahren: Kameras des Fahrzeugs durchschalten |
| F11 | Vollbild ohne Oberfläche |
| F3 | Performance-Fenster |

Fehler aus Skripten stehen im Panel *Log* (*View > Inspect > Log*).

## Projekte und Szenen

- **Projekt** = ein Ordner mit Szenen (`.fitzel`), Skripten (`scripts/`), Materialien und
  Assets. *File > New Project...* (Name, Ort, Skriptsprache Lua oder C#),
  *File > Open Project* (zuletzt benutzte oder *Browse folder...*), *File > Save Project*,
  *File > Save Project As...*.
- **Szenen** im Menü *Scene*: *New Scene...*, *Save Scene*, *Rename Scene...*,
  *Delete Scene...*, und darunter die Szenen des Projekts zum Umschalten.
  *Reload Models from Disk* lädt in Blender geänderte Modelle neu.
- *File > Game Settings...* legt die Startszene und weitere Spiel-Einstellungen fest.

## Die Reihenfolge der Level festlegen (nächstes Level laden)

In *File > Game Settings...* unter *Scene order* mit *+ Add scene* die Level eintragen und
mit *Up*/*Down* sortieren; *x* nimmt eins wieder heraus. Ein Skript geht dann mit
`Game.LoadNextScene()` (C#) bzw. `game.loadNextScene()` (Lua) zum nächsten Level und fragt
mit `Game.GetCurrentScene()` bzw. `game.currentScene()`, welche Szene gerade läuft. Nach dem
letzten Level lädt `LoadNextScene` nichts — was dann kommt, entscheidet das Skript. Die
Szenen der Reihenfolge kommen immer mit in den Export.

## Exportieren

*File > Export Game...* baut das Spiel als eigenständigen Ordner mit `player.exe`
(ohne Editor); *File > Export for Web...* baut es für den Browser. Vorher die Startszene
in *File > Game Settings...* wählen. Details: README, Kapitel „Shipping a game“.

*File > Test in Browser* (oder **Web** neben *Play*, Strg+F5) exportiert das gespeicherte
Projekt für den Browser und spielt es in der **View „Web browser“** -- ein Editor wie die
3D-Views, den jeder Bereich über sein Dropdown zeigen kann. Test in Browser setzt sie dorthin,
wo die benutzte 3D-View war; *Close* gibt den Bereich zurück. Noch einmal, und die Seite lädt
neu. Ein Klick in die Seite gibt ihr die Tastatur (Entf, Strg+Z & Co. lassen sie dann in
Ruhe). Oben: *Export & reload*, *Reload* (F5), *Inspector* (F12), *Own window*, *Close*,
Adresse und Bilder pro Sekunde (die stehen auch neben *Play*). „Click to play“ wird selbst
gedrückt, die Konsole der Seite steht im Log (`[Web] ...`). Den Inspektor -- und Vollbild
oder Pointer-Lock -- gibt es nur im eigenen Fenster: *Own window* bzw. *Inspector* holt die
Seite dorthin (unter Windows und macOS spielt sie vorerst immer dort). Getestet wird der
gespeicherte Stand: erst speichern (Strg+S). Linux braucht WebKitGTK (`libwebkit2gtk-4.1-0`).

## Der Bildeditor (Image editor)

*View > Assets > Image editor* oder Rechtsklick auf eine Textur im Asset-Browser: ein
kleines Photoshop mit Photoshops Werkzeugen, Menüs und Tasten. Ebenen stehen rechts unter
*Layers*; *File > Save* schreibt die Datei, Materialien zeigen sie sofort neu. Eine `.psd`
behält Ebenen, Masken und Ebenenstile.

Öffnen kann er PNG, JPG, TGA, BMP, GIF, PSD und **AVIF**; speichern alles davon außer GIF.
Eine AVIF öffnet sich so, wie sie gezeigt werden soll -- mit Ausschnitt, Drehung und
Spiegelung aus der Datei, 10 und 12 Bit auf 8 Bit gebracht, bei einer Animation das erste
Bild. Gespeichert wird sie mit Qualität 85 in 4:4:4 (keine halbierten Farben, Kanten in
Texturen bleiben sauber), mit Alpha nur, wenn etwas durchsichtig ist: eine 4K-Fototextur
wird etwa ein Fünftel bis ein Zehntel so groß wie als PNG und sieht gleich aus. Als Textur
für Materialien taugt AVIF nicht -- die lädt die Engine nicht --, dafür PNG, JPG oder TGA.

*Image > Trace to SVG* macht aus dem, was das Bild zeigt, eine Vektorzeichnung (`.svg`) –
der erste Schritt zu einem 3D-Objekt aus einem Bild, siehe
[Aus einem Bild ein 3D-Objekt](#aus-einem-bild-ein-3d-objekt-trace-to-svg-svg-extrude).

### Im Bildeditor ein Bild aus einem Prompt machen (ComfyUI)

Der Knopf *New image from prompt* in der Menüleiste des Bildeditors (auch *File*, oder
*Strg+Alt+N*) öffnet ein eigenes Fenster. Beschreiben, was das Bild zeigt, Größe wählen,
*Generate* (oder *Strg+Enter*). ComfyUI malt es; das Bild öffnet sich in einem neuen Tab,
benannt nach den ersten Wörtern des Prompts und noch nicht gespeichert (*Strg+S*). Mit
*Onto the open picture, as a layer* landet es stattdessen als Ebene im offenen Bild.
Während ComfyUI arbeitet, zeigt das Fenster den Schritt und eine Vorschau; der Editor
bleibt bedienbar, *Cancel* bricht ab.

Unter *Server* steht die Adresse (Standard `http://127.0.0.1:8188`, ein Rechner im LAN
geht auch, wenn ComfyUI mit `--listen` läuft); *Test* sagt, ob er antwortet, welche
Grafikkarte er hat und ob ihm Modelldateien des Workflows fehlen. Ein *Start command*
(z. B. `systemctl start comfyui`) wird ausgeführt, wenn der Server nicht antwortet.
Unter *Workflow*: eingebaut ist ComfyUIs Vorlage Z-Image Turbo (braucht
`z_image_turbo_bf16.safetensors`, `qwen_3_4b.safetensors`, `ae.safetensors`); ein eigener
Workflow wird in ComfyUI mit *File > Export (API)* gespeichert und hier mit *From a
file...* gewählt – wohin Prompt, Größe, Seed und Schritte gehen, steht darunter.

### Im Bildeditor ein Bild ins Projekt speichern (Save in assets)

*File > Save in assets...* (*Strg+Alt+S*, nur mit offenem Projekt) speichert ohne
Dateidialog in die Ordner des Projekts: Name, Ordner (`textures/`, wohin auch Importe
gehen, oder ein Ordner, in dem schon Bilder des Projekts liegen) und Format (PNG, JPG,
TGA – was Materialien lesen). Das Bild erscheint gleich unter *Assets*; der Tab ist danach
diese Datei, *Strg+S* speichert wieder dorthin. Gibt es den Namen schon, wird der Knopf
rot (*Replace*): Ersetzen ändert jedes Material, das die Datei benutzt. Ebenen werden in
die Datei zusammengefügt und bleiben im Editor erhalten.

### Im Bildeditor ein Bild mit KI vergrößern (Upscale)

*Image > Upscale (AI)...* macht das Bild zwei-, drei- oder viermal so groß, und zwar
nicht durch Verschmieren wie *Image size*, sondern mit einem neuronalen Netz, das die
Details zeichnet, die ein größeres Bild braucht. Alle Ebenen werden vergrößert, und das
Ganze ist ein einziger Schritt zum Rückgängigmachen. Das Netz läuft auf der Grafikkarte
im Editor selbst (OpenGL oder Vulkan), ohne Python und ohne Server. Ein 1024er-Bild
dauert auf einer schnellen Karte ein bis zwei Sekunden. Der Editor bleibt dabei flüssig,
*Cancel* (Esc) bricht ab, und das Bild bleibt dann, wie es war.

**Network** – mitgeliefert sind drei Netze von Real-ESRGAN:

| Netz | wofür |
|---|---|
| *Photo & texture* (x4plus) | Fotos, Texturen, Renderbilder. Das beste und langsamste der drei. |
| *Drawing & flat colour* (x4plus anime) | Zeichnungen, Comics, Icons: klare Linien, glatte Flächen. Auf Fotos wirkt es wie ein Comic. |
| *Fast* (general v3) | Etwa zehnmal schneller. *Denoise* stellt ein, wie viel Rauschen und JPEG-Blöcke es entfernt (0 behält die eigene Struktur des Bildes). |

*Folder...* nimmt eigene Netze aus einem Ordner dazu (`.pth` oder `.safetensors`), zum
Beispiel ComfyUIs `models/upscale_models`. Im Editor selbst laufen ESRGAN-Netze (das sind
die meisten „4x-...“-Modelle, die man im Netz findet: UltraSharp v1, Remacri, Siax …) und
Compact-Netze. Andere Bauarten werden ausgegraut angezeigt, und der Tooltip sagt, was sie
sind. *ComfyUI...* holt die Upscale-Modelle des ComfyUI-Servers, den auch *New image from
prompt* benutzt (Adresse und Start-Kommando stehen dort). Über ComfyUI laufen auch
Transformer wie DAT oder HAT, zum Beispiel 4x-UltraSharpV2.

**Keep grain** – Netze halten feine Körnung (Beton, Rost, Erde, Haut) für Rauschen und
glätten sie weg, dann wirkt die Textur wachsig. Dieser Regler holt die Details des
Originals in dem Bereich zurück, den das Original selbst tragen konnte (Strukturen von
ein bis drei seiner Pixel). Noch feinere Details bleiben die des Netzes. Für Texturen
0,5 bis 1, für saubere Zeichnungen *off*.

**Tiling** – eine kachelbare Textur bleibt kachelbar: Jede Kante bekommt beim Rechnen die
gegenüberliegende Seite als Umgebung. *Auto* erkennt das selbst (der Dialog sagt, was er
sieht), *Seamless* erzwingt es, *Off* schaltet es ab.

Durchsichtiges wird mitgedacht. Unter ganz durchsichtigen Pixeln steht oft Schwarz; das
füllt der Editor vorher mit den Farben der Umgebung auf, damit kein dunkler Rand
entsteht. Weiches Alpha (Rauch, Glas, weicher Pinsel) geht ebenfalls durch das Netz.
Hartes Alpha (Blätter, Zaun) wird glatt vergrößert und bei der Hälfte scharf
abgeschnitten, das gibt runde, saubere Konturen statt Ringen. Ebenen, auf denen nur
wenig gemalt ist, rechnet er nur dort, wo etwas ist.

Große Bilder werden in Stücken mit 48 Pixeln Rand gerechnet (beim schnellen Netz 24),
so groß, wie ein Viertel des freien Grafikspeichers erlaubt. Die Nähte sieht man nicht.
`upscalecheck` misst das und vergleicht die Netze mit PyTorch.

### Im Bildeditor eine Normal Map erzeugen

*Image > Generate normal map...* liest die Helligkeit des Bildes als Höhe und legt die
Normal Map in einem eigenen Tab an (`<name>_normal`); das Bild selbst bleibt unverändert.
Während der Dialog offen ist, zeigt der Tab das Ergebnis sofort: *Strength* (wie steil),
*Smoothing* (Körnung und JPEG-Blöcke glätten), *Flatten light* (bei Fotos: großflächige
Schattierung herausnehmen, sonst wird der Lichtabfall zur Schräge), *Dark is high*
(Fugen und Risse, die hell sind; oder Beulen zu Dellen machen) und die Richtung von Grün:
*Up (OpenGL)* für fitzel, glTF, Blender, Unity, *Down (DirectX)* für Unreal. *OK* behält den
Tab, *Cancel* verwirft ihn. Mit *Strg+Alt+S* landet die Map danach im Ordner ihrer Textur.

### Im Bildeditor ein Material aus den Ebenen bauen

*Image > Build material from layers...* (mit offenem Projekt) macht aus einem Bild mit
Ebenen ein ganzes Material. Was eine Ebene ist, sagt das **letzte Wort ihres Namens**:

| letztes Wort | wird |
|---|---|
| Normal, nrm | Normal Map |
| Height, Bump, Displacement, Höhe | Normal Map (wenn es keine Normal-Ebene gibt) |
| Roughness, Rough, Rauheit | Rauheit |
| Gloss, Smoothness, Glanz | Rauheit, umgekehrt |
| Metal, Metallic, Metall | Metall |
| AO, Occlusion | Ambient Occlusion |
| Emission, Emissive, Glow, Leuchten | Leuchten |
| Opacity, Alpha, Cutout, Deckkraft | Transparenz (Cutout) |

„map“, „copy“ und Zahlen am Ende zählen nicht („Normal map“, „Roughness copy 2“),
CamelCase und Unterstriche gehen auch („brick_normal“, „WallRoughness“). Nur das letzte
Wort: „Metal plate“ ist eine Farbebene. **Alle anderen sichtbaren Ebenen** ergeben
zusammen die Farbtextur, so wie man sie sieht. Map-Ebenen zählen auch versteckt – man kann
sie ausblenden, während man an der Farbe malt; wo sie durchsichtig sind, gilt der neutrale
Wert (flach, mittleres Grau, kein Metall, keine Verdeckung, kein Leuchten, deckend).

Der Dialog zeigt für jede Ebene, was sie wird, und welche Dateien entstehen:
`<name>_color.png`, `_normal.png`, `_orm.png` (Rauheit, Metall und AO in einem Bild, wie
die Materialien es lesen), `_emission.png`, `_opacity.png`. *Build* schreibt sie und legt
in der Materialbibliothek das Material `<name>` an – oder aktualisiert es, wenn es das
schon gibt: Neu bauen ändert also das Material, das die Objekte schon tragen. Nur die Maps
richten sich nach den Ebenen; Glas, Tönung und die anderen Einstellungen bleiben. Die
Regler für Rauheit und Metall stehen danach auf dem Mittelwert ihrer Map. Gespeichert wird
das Material mit dem Projekt (*File > Save*).

### Im Bildeditor eine Ebenenmaske anlegen und bemalen

Der Maskenknopf unter der Ebenenliste (Rahmen mit Kreis) oder *Layer > Layer mask >
Reveal all / Hide all / Reveal selection / Hide selection*. Mit einer Auswahl wird sie zur
Maske. Danach malen alle Werkzeuge auf der Maske: Schwarz verbirgt, Weiß zeigt, Grau halb;
Verlauf, Filter und *Strg+I* (Umkehren) gehen auch. Die Maskenminiatur neben der Ebene:
Klick = Maske bemalen, Klick aufs Ebenenbild = wieder die Ebene bemalen (oder *Strg+\\*),
Shift+Klick = Maske aus/an, Alt+Klick = Maske allein anzeigen, Strg+Klick = Maske als
Auswahl. *Layer > Layer mask > Apply* rechnet sie in die Transparenz ein, *Delete* wirft sie weg.

### Im Bildeditor einen Schlagschatten, eine Kontur oder einen Schein geben (Ebenenstil)

Der *fx*-Knopf unter der Ebenenliste, Doppelklick aufs Ebenenbild oder *Layer > Layer
style*: Schlagschatten (*Drop shadow*), Kontur (*Stroke*), Schein nach außen/innen (*Outer
glow*, *Inner glow*), Schatten nach innen (*Inner shadow*), abgeflachte Kante und Relief
(*Bevel & emboss*), Farb- und Verlaufsüberlagerung. Links Effekte an- und abhaken, rechts
ihre Werte; das Bild zeigt es sofort, *OK* behält es als einen Schritt, *Cancel* nimmt es
zurück. Die Effekte folgen der Form der Ebene, auch wenn man weitermalt. *Fill* (rechts
neben dem Schloss) blendet die Ebene selbst aus, die Effekte bleiben. Unter *Blending
options* gibt es fertige Stile (Sticker, Raised, Glow, Pressed in); *Layer > Layer style*
kann Stile kopieren, einfügen und löschen.

### Im Bildeditor nach Farbe auswählen (Color range)

*Select > Color range...* öffnet rechts ein Panel. Ins Bild klicken nimmt die Farbe dort
auf (Shift+Klick fügt eine hinzu, Alt+Klick nimmt eine weg); *Fuzziness* bestimmt, wie
ähnlich eine Farbe sein muss – es läuft weich aus. Statt Farben zu klicken: *Select* auf
*Reds*, *Blues*, *Highlights*, *Shadows*, *Skin tones* usw. Die kleine Vorschau zeigt die
Auswahl (weiß = ausgewählt) oder das Bild, *Invert* kehrt um, die vier Knöpfe ersetzen die
alte Auswahl oder addieren dazu. *OK* (Enter) übernimmt, *Cancel* (Esc) verwirft.
Für eine zusammenhängende Fläche einer Farbe ist der Zauberstab (*W*) schneller.

## Musik machen: der Song Sequencer

**View → Assets → Song Sequencer** ist ein kleiner DAW im Editor. Ein Song hat
drei Arten von Spuren:

- **Instrument** – ein Instrument und die MIDI-Clips, die es spielt. Das
  Instrument wählt der Knopf im Spurkopf: ein fitzel-Synth-Patch (die
  Werks-Patches *Keys, Saw Lead, Square Lead, Bass, Pluck, Soft Pad, Strings,
  Organ, Bell* oder die eigenen aus dem Synth-Panel), das **Drumkit**
  (General-MIDI-Belegung: 36 Kick, 38 Snare, 42/46 Hi-Hat, 49 Crash …) oder ein
  **VST3-Instrument** aus `~/.vst3`, `/usr/lib/vst3`, `/usr/local/lib/vst3`.
  **E** neben einem VST3-Instrument öffnet sein eigenes Fenster; was dort
  eingestellt ist, wird mit dem Song gespeichert.
- **MIDI** – MIDI-Clips, die das Instrument einer *anderen* Spur spielen, auf
  einem eigenen MIDI-Kanal (für Plugins, die mehrere Stimmen gleichzeitig
  spielen).
- **Audio** – Clips aus Sounddateien (wav, ogg, mp3, flac).

### Einen Song anlegen und speichern

**Song → New** beginnt mit Drums, Keys und Bass. **Ctrl+S** speichert nach
`content/songs/<name>.json` im Projekt (beim ersten Mal wird nach dem Namen
gefragt). Vor **Play** speichert der Editor den offenen Song selbst, damit das
Spiel spielt, was man gerade hört.

### Clips

- **Doppelklick** auf eine leere Stelle einer Instrument- oder MIDI-Spur: ein
  Clip von einem Takt. Mit **Draw** (Taste 2) zieht man ihn so lang, wie er sein
  soll.
- **Ziehen** verschiebt (auch auf eine andere Spur derselben Art),
  **Strg+Ziehen** kopiert, die **Kanten ziehen** kürzt oder verlängert. Alles
  rastet auf das Raster (**Grid** in der Transportleiste); **Alt** gedrückt
  halten setzt frei.
- Bei einem ausgewählten Audio-Clip sind oben die **Fade-Griffe**.
- Ein Sound aus dem **Assets**-Panel oder eine Datei aus dem Dateimanager wird
  auf eine Spur **fallen gelassen**; eine **MIDI-Datei** genauso (sie wird zu
  Spuren, Tempo inklusive, oder zu einem Clip auf der Spur darunter).
- Rechtsklick auf einen Clip: umbenennen, teilen, stumm, Inhalt loopen,
  Farbe, löschen.

Die Zahlen jedes Clips (Start, Länge, Loop) stehen über dem Editor unten und
lassen sich mit **−/+** um einen Rasterschritt ändern.

### Noten (Piano Roll)

Der ausgewählte Clip öffnet sich unten. **Doppelklick** setzt eine Note, mit
**Draw** zieht man sie gleich in der richtigen Länge. Noten **ziehen**
(Zeit und Tonhöhe), am **rechten Rand** länger machen, **Strg+Ziehen** kopiert,
**Rechtsklick** oder **Erase** (3) löscht. Unten malt man die **Velocity**: über
die Striche fahren. Die Tasten links spielen den Ton zum Anhören.
**Quantize** (Q), **Transpose** (±1, ±12 oder ↑/↓, mit Shift eine Oktave),
**×½ / ×2** und **Legato** wirken auf die ausgewählten Noten (oder alle).

### Einspielen und aufnehmen

**Keys** in der Transportleiste macht die Computertastatur zur Klaviatur:
`A W S E D F T G Z/Y H U J K O L P` sind C bis D# darüber, **−/+** wechseln die
Oktave. Ein MIDI-Keyboard (Linux) wählt man im Feld **MIDI in**. Gespielt wird
immer auf der ausgewählten Spur. **Record** (R) nimmt auf: der Song läuft los,
und was man spielt, landet in einem neuen Clip.

### Spuren im Mixer: Effekte, Sends, eigene Fader

Normal klingt der ganze Song gemeinsam über einen Kanal des Mixers (*Music*).
Eine Audio- oder Instrumentspur kann stattdessen einen **eigenen Mixer-Kanal**
bekommen: Rechtsklick auf den Spurkopf → **Output** → **New channel "Song:
Drums"** (oder ein Kanal, den es schon gibt). Der neue Kanal erscheint im
**Mixer**-Fenster und läuft in *Music* – die Musiklautstärke des Spiels gilt
also weiter. Dort hat die Spur alles, was ein Kanal kann: **Inserts** (EQ,
Kompressor, Hall … oder VST3-Effekte), **Sends** auf einen Hall-Bus, Fader,
Pan, Mute, Solo und Meter. Im Spurkopf steht der Kanal in Blau hinter dem
Namen; bei einer hohen Spur (Height → Medium) ist die Auswahl auch direkt in
der dritten Zeile.

Alle Ausgänge eines Songs entstehen in einem einzigen Renderdurchgang, eine
Spur im eigenen Kanal bleibt also sample-genau beim Rest. Gibt es den genannten
Kanal auf dem Pult nicht (eine andere Szene, ein umbenannter Kanal), klingt die
Spur im Song-Mix mit, und der Name im Spurkopf wird orange.

Im Mixer kann jeder Kanal so in einen anderen Kanal gehen statt auf den Master
(**Ausgang** unter Mute/Solo): eine Untergruppe. Eine Zuweisung, die eine
Schleife ergäbe, nimmt das Pult nicht an.

### Loop, Metronom, Export

Im oberen Teil des **Lineals** zieht man den Loop-Bereich auf (bei
eingeschaltetem Loop: Mitte verschiebt, Kanten ändern), **L** schaltet ihn ein.
Ein Klick in den unteren Teil setzt die Abspielposition. **C** ist das Metronom.
**Song → Export MIDI file** schreibt eine MIDI-Datei, **Bounce to WAV** rendert
den ganzen Song in den `sounds/`-Ordner des Projekts – alle Spuren, aber ohne
die Effekte der Mixer-Kanäle (die gibt es nur im laufenden Mixer).

### Den Song im Spiel abspielen

Ein Objekt mit der Komponente **Song Player** (Add → Audio → Song player) spielt
einen Song: Song wählen, „Play on start“ an, Kanal im Mixer (Standard
*Music*); Spuren mit eigenem Kanal gehen in diesen Kanal, fehlt er auf dem
Pult der Szene, in den Kanal der Komponente. **Loop** spielt den Loop-Bereich des Songs immer wieder (Intro, dann
Schleife), ohne Loop-Bereich den ganzen Song. Im Inspector hört man ihn auch
ohne Play. Skripte steuern ihn mit `song.*` (Spuren stumm schalten, Tempo,
Takt abfragen; siehe Lua-Referenz, Abschnitt 3.5.3).

### Tastenkürzel im Song Sequencer

| Taste | wirkt |
|---|---|
| Leertaste | Play / Stop |
| Pos1 / Ende | an den Anfang / ans Ende |
| ← / → | Abspielposition einen Rasterschritt (Shift: einen Takt) |
| 1 2 3 4 | Werkzeug Select / Draw / Erase / Split |
| S | ausgewählte Clips an der Abspielposition teilen |
| M | ausgewählte Clips stumm |
| L / C / R | Loop / Metronom / Aufnahme |
| Strg+C / X / V / D | Kopieren / Ausschneiden / Einfügen an der Abspielposition / Duplizieren |
| Entf | Auswahl löschen |
| Strg+Z / Strg+Y | Rückgängig / Wiederholen (mit Auswahl) |
| Strg+Mausrad | zoomen; Shift+Mausrad: seitwärts; Alt+Mausrad (Piano Roll): Zeilenhöhe |
| F | ganzen Song einpassen |

## Filme schneiden: der Video Sequencer

**View → Assets → Video Sequencer** ist ein Schnittprogramm im Editor: für den
Trailer, das Intro, das Video auf einer Werbetafel im Spiel. Links die
**Medien** (was man hereingeholt hat), in der Mitte das **Bild**, rechts die
Zahlen des ausgewählten Clips (der **Inspector**, ohne Auswahl die Einstellungen
des Films), unten die **Spuren** unter einem Zeitlineal.

Für Videos braucht der Video Sequencer **ffmpeg** auf dem Rechner (Linux
`sudo apt install ffmpeg`, Windows `winget install Gyan.FFmpeg`, macOS
`brew install ffmpeg`); der Build legt eine Kopie neben den Editor, sonst wird
es im PATH gesucht. Ohne ffmpeg gehen Bilder, Titel, Farben und Ton weiter, und
exportieren lässt sich als `.fvid` und WAV. Das fertige Spiel braucht nie ffmpeg:
es spielt nur, was der Video Sequencer exportiert.

### Medien hereinholen

- **Import...** im Medien-Bereich (oder *File → Import media*) holt Dateien von
  überall: Videos (mp4, mov, mkv, webm, avi, gif …), Bilder (png, jpg, bmp, tga,
  psd) und Sounds (wav, ogg, mp3, flac, m4a).
- **From the project** listet, was das Projekt schon hat: die Aufnahmen des
  Recorders (`recordings/`), Bilder, Sounds und die **Songs des Song
  Sequencers**. Ein Song wird beim Einfügen selbst gebounct und neu gebounct,
  sobald er im Song Sequencer gespeichert wird.
- Dateien aus dem Dateimanager auf das Fenster **fallen lassen**; auf die Spuren
  fallen gelassen, landen sie gleich dort, wo sie fallen. Bilder und Sounds aus
  dem **Assets**-Panel lassen sich ebenso auf eine Spur ziehen.
- Videos werden nicht ins Projekt kopiert (Aufnahmen sind groß): der Film nennt
  Dateien im Projekt relativ, alle anderen mit vollem Pfad.

### Clips auf den Spuren

- Aus den Medien auf eine Spur **ziehen**: der Clip liegt, wo er fällt.
  **Doppelklick** auf ein Medium legt es an die Abspielposition, auf eine freie
  Spur.
- Videospuren liegen übereinander: die **oberste deckt die darunter**, V1 ist
  ganz unten. Ein Video bringt seinen Ton mit; Audiospuren darunter tragen Musik
  und Geräusche.
- Einen Clip **ziehen** verschiebt ihn (auch auf eine andere Spur derselben Art),
  **Alt+Ziehen** kopiert, die **Kanten ziehen** kürzt vorne oder hinten (vorne
  rückt dabei der Einstiegspunkt in der Quelle mit, über ihren Anfang hinaus geht
  es nicht). Die beiden **oberen Ecken** ziehen blenden ein und aus.
- Alles landet auf einem Frame und rastet an Schnitten, Abspielposition und
  Bereichsgrenzen in der Nähe ein (**Snap**, **N**; **Strg** beim Ziehen hält das
  Einrasten aus). Während des Ziehens zeigt ein Tooltip Start, Länge oder Fade.
- Zwei Clips, die sich **auf einer Spur überlappen**, werden zur **Überblendung**:
  der spätere blendet über die Überlappung auf, der Ton wechselt mit gleicher
  Leistung. Wieder auseinandergezogen ist es ein harter Schnitt.
- **S** schneidet an der Abspielposition (die ausgewählten Clips, sonst alle
  darunter), **Entf** löscht, **Shift+Entf** löscht und schließt die Lücke.
- Rechtsklick auf einen Clip: schneiden, kopieren, duplizieren, löschen,
  **Geschwindigkeit** (¼× bis 8×), den Ton eines Videos aus- oder auf **eine
  eigene Spur** legen, Fades.
- Im Spurkopf: **Auge** (Bild aus), **Lautsprecher** (stumm), **Schloss**
  (nichts darauf bewegt sich); Rechtsklick für Name, Lautstärke, neue Spuren,
  Spur löschen.

### Titel, Farben und das Bild

- **+ Title** (oder **T**) legt einen Titel an die Abspielposition, über die
  Bilder. Text (mehrzeilig), Schrift, Größe (in Prozent der Bildhöhe), Farbe,
  fett, Schatten, Ausrichtung, **Kontur** und eine **Platte** dahinter stehen im
  Inspector.
- **+ Colour** ist eine einfarbige Fläche – schwarz für eine Blende durch
  Schwarz.
- Im **Bild** wählt ein Klick den Clip, der dort zu sehen ist. Den gewählten
  **ziehen** verschiebt ihn (die Mitte rastet ein), eine **Ecke** ändert die
  Größe, der **Knopf darüber** dreht (Shift: in 15°-Schritten).
- **Moves over the clip** im Inspector bewegt einen Clip von seiner
  Start-Stellung zu seiner End-Stellung (Position, Größe, Drehung, Deckkraft);
  *A slow zoom in* ist der Ken-Burns-Effekt für Fotos. Im Bild stellt man die
  Start-Stellung ein, solange die Abspielposition in der ersten Hälfte des Clips
  steht, sonst die End-Stellung.
- *Fills the frame*: ganz zu sehen (mit Balken), Bild füllend (beschnitten) oder
  auf das Bildformat gezogen.
- **View → Safe areas** zeigt die Ränder, die ein Fernseher abschneiden kann.

### Abspielen

**Leertaste** spielt und hält an, mit Ton. **J K L** springen zurück / halten /
spielen, **← →** gehen einen Frame (Shift: eine Sekunde), **↑ ↓** zum Schnitt
davor / danach. Ein Klick ins Lineal setzt die Abspielposition. **I** und **O**
setzen den Bereich (für den Export und den Loop), **Alt+X** löscht ihn.

### Exportieren

**Export...** (Strg+E) fragt nach Art, Größe, Bildrate, Qualität, Bereich und
Datei und schreibt im Hintergrund – der Editor bleibt bedienbar, der Fortschritt
steht oben rechts, **Cancel** bricht ab und lässt keine halbe Datei liegen.

| Art | wofür |
|---|---|
| MP4 (H.264) | zum Teilen und Hochladen, spielt überall |
| MP4 (H.265) | halb so groß bei gleichem Bild |
| WebM (VP9) | fürs Web |
| MOV (ProRes) | wenig komprimiert, zum Weiterschneiden in einem anderen Programm |
| Game video (.fvid) | nur Bild, für einen Bildschirm im Spiel (Material mit Video); landet in `videos/` und ist sofort ein Asset. Braucht kein ffmpeg |
| Sound only (WAV) | nur der gemischte Ton, nach `sounds/` |

Was exportiert wird, ist genau das Bild aus der Vorschau – beide zeichnet
derselbe Compositor, die Vorschau nur kleiner.

### Speichern

**Strg+S** speichert nach `content/films/<name>.json` im Projekt (beim ersten
Mal wird nach dem Namen gefragt), **File → Open** öffnet die Filme des
Projekts. Der zuletzt offene Film ist beim nächsten Start wieder da. Vor
**Play** speichert der Editor den offenen Film selbst.

### Tastenkürzel im Video Sequencer

| Taste | wirkt |
|---|---|
| Leertaste | Play / Pause |
| J / K / L | eine Sekunde zurück / anhalten / abspielen |
| ← / → | einen Frame (Shift: eine Sekunde) |
| ↑ / ↓ | zum Schnitt davor / danach |
| Pos1 / Ende | an den Anfang / ans Ende |
| S (oder Strg+K) | an der Abspielposition schneiden |
| T | Titel an der Abspielposition |
| I / O / Alt+X | Bereich beginnt / endet hier / kein Bereich |
| Entf / Shift+Entf | löschen / löschen und Lücke schließen |
| Strg+C / X / V / D / A | Kopieren / Ausschneiden / Einfügen an der Abspielposition / Duplizieren / alles |
| Strg+Z / Strg+Y | Rückgängig / Wiederholen (mit Auswahl) |
| Strg+S / Strg+E | Speichern / Exportieren |
| Alt+Ziehen / Strg+Ziehen | kopieren / ohne Einrasten |
| Mausrad / Strg+Mausrad / Shift+Mausrad | seitwärts / zoomen / Spuren hoch und runter |
| F / N | ganzen Film einpassen / Snap an und aus |

## Welches Panel wofür

Alle Panels öffnet das Menü **View**; die häufigsten auch die Toolbar.

| Gruppe | Panel | wofür |
|---|---|---|
| World | World generator | eine ganze Landschaft aus Region und Seed: Gelände, Meer, Flüsse, Städte und Dörfer, Straßen mit Brücken, Höfe, Wald, Felsen – Karte vorab, dann Generate. Oder „A real place“: ein Quadrat einer echten Karte (OpenStreetMap, über den lokalen Cache fitzelgeo) mit echtem Gelände, Gebäuden, Straßen, Flüssen und Wäldern; für jedes Gebäude wählt der Generator aus Grundriss, Geschossen, Dichte und Ortsart den passenden Haus-, Block-, Hallen- oder öffentlichen Gebäudetyp |
| World | Terrain | Gelände anlegen und erzeugen (Größe, Höhe, Rauschen) |
| World | Terrain sculpt | Gelände formen: anheben, senken, glätten, Erosion (Pinsel) |
| World | Terrain paint | Bodenschichten malen (Gras, Fels, Sand …) |
| World | Water / Rivers & brooks | Seen und Meer / Flüsse und Bäche |
| World | Sky & atmosphere | Wolkenschichten, Dunst |
| World | Weather & audio | Wetter-Presets, Regen, Sturm, Umgebungsklang |
| World | Environment | Tageszeit, Sonne, Himmelsbild |
| World | Post processing / Shadows & reflections | Bildlook, Schatten- und Spiegelqualität |
| Planting | Vegetation / Scatter / Tree generator | Bäume, Wälder, Gras / Objekte streuen / eigene Bäume |
| Construct | Roads | Straßen: Toolbar-Knopf Road editor, Klick = Punkt, Ziehen = verschieben, Strg+Ziehen = Höhe, Entf = Punkt löschen, dann Build |
| Construct | Splines & bridges | Zäune, Mauern, Gleise, Brücken entlang einer Kurve |
| Construct | City / Town generator / Houses / Buildings | Städte und Gebäude erzeugen |
| Construct | Level generator / Stairs / Street signs | Levels, Treppen, Straßenschilder |
| Construct | Vehicle / Glider | Fahrzeug und Gleiter einstellen |
| Objects | Modeling / Mesh paint / UV editor / Procedural | Mesh bearbeiten / bemalen / UVs abwickeln / prozedurale Objekte |
| Objects | 3D cursor / Grid / Object icons | 3D-Cursor, Raster, Icons der Lichter, Kameras, Sounds … |
| Assets | Materials / Models / Prefabs / Assets | Materialien, Modelle, Prefabs, alle Dateien des Projekts |
| Assets | Scripts / C# Editor | Lua- bzw. C#-Skripte schreiben |
| Assets | Image editor / Wave editor / Synth | Texturen, Sounds, Synthesizer |
| Assets | Song Sequencer | Musik: Audio-, Instrument- und MIDI-Spuren, VST3-Instrumente, Piano Roll |
| Assets | Video Sequencer | Filme schneiden: Aufnahmen, Bilder, Titel, Songs; Export als MP4, WebM, ProRes, .fvid |
| Assets | Retarget animations / Hold Pose Studio | Animationen auf andere Figuren übertragen / Haltepose |
| Assets | Assistant (AI) | dieser Assistent |
| Presentation | Camera / Camera path / Timeline / Sequencer | Kameras, Kamerafahrten, Animation, Schnitt |
| Presentation | Animation graph | Zustandsautomat für Figuren-Animationen |
| Presentation | Behaviour | Verhalten eines Objekts als Graph aus Ereignissen und Aktionen zusammenklicken |
| Presentation | Render | Offline-Bild mit dem Pathtracer |
| Presentation | Strahl (scene script) | Szenen für den Pathtracer als Skript schreiben, mit Live-Vorschau ([strahl.md](strahl.md)) |
| Presentation | Mixer / Recorder / UI Overlay | Mischpult, Aufnahme, Spiel-Oberfläche |
| Inspect | Performance (F3) / Stats / Log | Framezeit, Zahlen, Ausgaben und Fehler |

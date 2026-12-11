# Fitzel — Feature-Übersicht

Stand: 2026-10-16. Die Details stehen in der [README](../README.md), die Lua-API in
[lua-scripting.md](lua-scripting.md), die C#-API in [csharp-scripting.md](csharp-scripting.md).

Fitzel ist eine C++20-Engine mit Editor (`sandbox.exe`) und einem Player ohne Editor
(`player.exe`). Sie zeichnet über OpenGL 3.3 oder Vulkan 1.3, hinter einer eigenen Schnittstelle
([rhi.md](rhi.md)). Im Editor baut man ganze Welten (Landschaft, Straßen, Städte, Himmel
und Wetter, offenes Meer), modelliert und animiert Objekte und schreibt das Spiel dazu in Lua
oder C#; „Export Game“ macht daraus ein eigenständiges Spiel für Windows oder Linux, „Export
for Web“ eines für den Browser. Die Beispiele reichen vom Rennspiel
über Shoot'em-up, Flipper und Sokoban bis zum Rhythmusspiel, einem Doom-Klon (DARKNESS) und
einem Echtzeitstrategiespiel (STEELWARS). Dazu kommen ein Pfadtracer
für Standbilder und ein Synthesizer für eigene Musik.

## Landschaft

- **Weltgenerator** (View > World > World generator): eine ganze Landschaft aus einer Region
  und einem Seed, bei der jeder Teil die anderen kennt – in der Reihenfolge, die das Land
  vorgibt: Gelände und Meer → wohin das Wasser abfließt (Flüsse und Bäche, per
  Priority-Flood gefunden und mit dem Fluss-Löser geprüft, dass sie bis zur Mündung fallen)
  → wo Menschen siedeln (flach, trocken, nah am Fluss, nie darin; das Straßenraster folgt
  dem Fluss oder den Höhenlinien) → wie man hinkommt (A* über das Gelände mit
  Steigungsgrenze, Serpentinen, Brücken über jedes Wasser, Viadukte über Schluchten,
  T-Anschluss an die Randstraße jedes Orts, Straßen, die über den Kartenrand weiterlaufen)
  → Höfe an den Landstraßen → Wald aus den Arten der Region → Felsen an Felshängen, in
  ihrem Schuttfuß und über der Baumgrenze. Jede Region liegt an einem Ort (Mittelgebirge
  bei Kassel, Alpental bei Innsbruck, Fjordland bei Bergen …); Datum und Uhrzeit sind
  einstellbar, und die Planungskarte zeigt den Schatten der Berge zu dieser Zeit – auch den
  der Gipfel außerhalb der Karte –, bevor generiert wird. Den Wald wächst der Baumgenerator: jede Zeile unter „Trees“ ist eine seiner
  Vorlagen (mit dem Seed der Welt frisch gewachsen) oder ein eigener Baum aus `trees/`,
  mit ihrem Anteil; „Edit“ öffnet den Baum im Baumgenerator, und was man dort speichert,
  pflanzt die Zeile; „Plant now“ setzt die Arten, ohne die Welt neu zu erzeugen. Sieben Regionen (Mittelgebirge,
  Alpental, Flussniederung, Küste, Fjordland, Canyon, Insel) legen das alles in einer Zeile
  fest, bis zum Gestein und zur Dachfarbe (Schiefergebirge: Schiefer am Hang und auf den
  Dächern); jeder Wert bleibt einstellbar, jede Stufe abschaltbar. Die Karte des Plans
  steht im Panel, bevor etwas gebaut wird; ein Klick darauf fliegt die Kamera hin. Gebaut
  wird mit den vorhandenen Generatoren (Terrain, Flüsse, Town generator, Straßen, Häuser,
  prozedurale Felsen, Vegetation), das Rezept wird mit der Szene gespeichert. Geprüft mit
  `worldcheck` (jede Region über ein Dutzend Seeds; `--map` zeichnet einen Plan).
  **Urbanität** (Character > Settlement): ein Regler von Wildnis (Weiler) über Bauernland
  (Dörfer, ein Marktflecken) und Kleinstadtland bis zur Stadtregion und Metropole. Die Orte
  bilden eine Hierarchie wie ein echtes Land: der größte auf dem besten Platz (eine Stadt
  überspannt ihren Fluss, gern an einem Zusammenfluss oder einer Mündung), die mittleren
  mit Abstand um ihn verteilt, Dörfer füllen das Land dazwischen, Höfe den Rest; Vororte
  wachsen am Stadtrand, nach dem Straßenraster der Stadt ausgerichtet und bevorzugt dort,
  wo eine Straße hinausführt („Wolfsborn-Nord“). Findet das Gelände keinen Platz für die
  volle Größe, wird die Stadt kleiner, notfalls eine Kleinstadt. Das Straßennetz folgt der
  Hierarchie: große Orte werden zuerst und direkt verbunden, Stadt- und Fernstraßen sind
  ein bis zwei Meter breiter als Dorfstraßen. Die Anzahlen (Städte, Vororte, Kleinstädte,
  Dörfer, Höfe) folgen der Urbanität und der Kartengröße, bis man eine von Hand setzt;
  „Farmland“ regelt, wie viel Land bewirtschaftet wird. Alte Rezepte behalten ihre
  eigenen Anzahlen. `worldcheck` prüft Abstände nach Rang, Vororte am Stadtrand, breitere
  Hauptstraßen und einen Regler-Durchlauf über zwei Regionen (`WC_URBAN=` für `--map`).
  **Autobahnen** (Roads > Autobahns; Mittelgebirge, Alpental, Flussniederung und Küste
  haben eine): vor den Landstraßen geplant, vom einen Kartenrand zum gegenüberliegenden,
  an der größten Stadt in ein paar hundert Metern Abstand vorbei, um jeden Ort herum,
  tief und eben, wo das Land es erlaubt. Die Trasse besteht aus langen Geraden und
  Bögen mit großem Radius (bis 900 m), ihre Höhe ist die 4-%-Gradiente, auf der die
  Straße gebaut wird – wo die hoch über dem Talgrund steht, wird sie Talbrücke. Jede
  Landstraße, die sie kreuzt, geht darüber (Brücke mit Rampen, notfalls über ihre eigene
  Flussbrücke hinweg), darunter durch (Durchlass im Damm, oder im Trog) oder die
  Autobahn wird angehoben. `worldcheck` prüft 4 %, Radien, Ortsabstand, Rand zu Rand und
  dass keine Querung niveaugleich ist. Alte Rezepte bleiben ohne Autobahn. Echte Orte
  legen ihre Autobahnen (zwei Richtungsfahrbahnen) mit Fahrstreifen, Standstreifen und
  Quergefälle an.
  - **Ein echter Ort** („A real place“): statt einer erfundenen Region ein Quadrat einer
    echten Karte (500 m bis 4 km), ausgewählt auf einer OpenStreetMap-Karte im Panel –
    Ortssuche, ziehen, zoomen, Klick setzt die Mitte. Gelände aus dem Höhenmodell
    (Terrarium-Kacheln, fein über dem Quadrat, grob 24 km drumherum, sodass die Berge
    am Horizont die echten sind), Flüsse und Bäche mit ihrer Breite von der Karte,
    Gebäude auf ihren echten Grundrissen, Straßen mit ihren Namen, Wälder dort, wo die
    Karte sie hat, und die einzeln kartierten Bäume (Straßenbäume, Parkbäume) mit ihrer
    Gattung. Der Generator **entscheidet aus der Bebauung**, was er für jedes Gebäude
    baut: Grundfläche und Rechteck (Breite, Tiefe), Geschosse von der Karte oder aus dem
    Ort geschätzt, wie dicht es ringsum bebaut ist, ob es Wand an Wand steht, in
    welcher Landnutzung (Wohngebiet, Hof, Gewerbe) und in welcher Art Siedlung (Stadt,
    Kleinstadt, Dorf, Weiler, Einzelhof – nach Gebäudezahl und Dichte) – daraus ein
    Haustyp des Hausgenerators in der echten Größe (Einfamilienhaus, Stadtvilla,
    Bungalow, Bauernhaus, Reihenhaus, Doppelhaus, Cottage), ein Wohn- oder Bürogebäude
    mit seinen Geschossen, ein Hochhaus, eine Halle oder ein öffentliches Gebäude
    (Kirche, Schule, Kindergarten, Rathaus, Feuerwehr, Bahnhof, Supermarkt, Kino …);
    Garagen und Schuppen bleiben weg. Straßen nach ihrer Klasse (Autobahn bis Feldweg:
    Breite, Mittel- und Randlinien, Pflasterkanten), so breit, wie die Häuser beidseits
    Platz lassen. Die Region (Mittelgebirge, Alpental, Flachland, Küste, Fjord) liest er
    aus Relief und Meer, die Baumarten aus den Blatttypen der kartierten Wälder (sonst
    aus Region und Höhe), die Dachfarbe aus den Dachfarben der Karte, die Sonne aus
    Breite, Länge und Zeitzone des Orts. Im Plan zeigt jedes Gebäude farbig, was gebaut
    wird, und beim Darüberfahren warum. Gebaut wird mit dem Stadtgenerator (ein neues
    Straßenmuster „echt“: Straßen und Grundstücke der Karte, gespeichert mit der Szene),
    das Höhenmodell und die Waldkarte werden mit der Szene gespeichert. Ein echter Ort
    bringt immer sein eigenes Gelände mit („Terrain & sea“ gibt es dort nicht); fehlt
    eine Höhenkachel, füllen die Nachbarn die Lücke, und das Panel sagt es.
  - **Eisenbahnen eines echten Orts**: jedes Gleis der Karte (Hauptbahn, S-/Stadtbahn,
    Schmalspur, Anschluss- und Abstellgleise, stillgelegte Strecken; Straßenbahnen in
    der Straße) als Gleis-Spline auf einem eigenen **Planum**: eine glatte Gradiente,
    nicht steiler als die Bahn steigt (2,5 %, Stadt- und Schmalspur 4 %), Hügel
    angeschnitten, Senken aufgedämmt – Damm und Einschnitt mit 1:1,5-Böschungen ins
    Gelände modelliert. Gleise nebeneinander (zweigleisige Strecke, Bahnhof) liegen auf
    einem Planum, ein Abzweig auf der Höhe des Gleises, das er verlässt. Über Straßen,
    Flüsse und andere Strecken auf **Eisenbahnbrücken** (Brücken-Spline mit Gleis auf
    dem Überbau, zwei Gleise auf einer Brücke, wo beide queren; ein neues Brücken-Preset
    „Railway bridge“ und die Einstellung „Track“ im Brückenpanel); wo eine Straße im
    kurzen Tunnel unter dem Damm durchführt, bleibt sie und bekommt ihre Brücke. Die
    Bahn steigt dafür höchstens 3,2 m, die Straße taucht für den Rest der 6,7 m
    Durchfahrtshöhe ab. Unter Straßenbrücken (aus der Karte jetzt echte Fahrbahnplatten)
    liegt sie tief genug für Fahrdraht. Tunnel bleiben weg, das Gleis endet am Portal;
    Bahnsteige als Platten 0,76 m über Schienenoberkante. Ein neuer Lauf ersetzt die
    Gleise, die der Generator gelegt hat, von Hand gezogene Splines bleiben.
    `geocheck` prüft das an einer erfundenen Strecke, `--rails out.ppm` zeichnet die
    Gleise auf dem modellierten Gelände; `FITZEL_WORLDGEN_REAL=…:11` schaut auf die
    erste Bahnbrücke, `:12` neben das längste Gleis.
  - **fitzelgeo**, der lokale Karten-Cache: der Editor holt nichts selbst aus dem Netz,
    sondern fragt diesen Server auf dem eigenen Rechner (startet ihn, wenn er nicht
    läuft). Er holt Kartenbilder, Höhenkacheln und OSM-Geometrie (Overpass, je eine
    Abfrage für 2 × 2 Kacheln) einmal, legt sie auf der Platte ab und streamt sie von
    da an aus dem Cache – das zweite Laden eines Orts dauert Zehntelsekunden statt
    Minuten und geht offline. Die Höhenkacheln kommen zuerst: sie sind klein und schnell,
    die Geometrie kann bei ausgelastetem Overpass Minuten brauchen. Höflich zu den
    Diensten: Kartenbilder höchstens zwei
    gleichzeitig, Overpass eins nach dem anderen mit Warten, wenn er ausgelastet ist,
    Ortssuche höchstens einmal pro Sekunde. `fitzelgeo --bind 0.0.0.0` macht daraus einen
    gemeinsamen Cache im Netz (`FITZEL_GEO=host:port` für den Editor), `--offline` liefert
    nur den Cache, `--prefetch LAT LON GRÖSSE` füllt ihn ohne Server. Geprüft mit
    `geocheck` (Kachelmathematik, Kachelformat, Multipolygone, Zuschnitt, Nahtlosigkeit
    des Geländes, die Entscheidungen an einem erfundenen Dorf; `--live LAT LON GRÖSSE`
    lädt einen echten Ort zweimal – das zweite Mal aus dem Cache).

- **Unendliches Terrain**, prozedural erzeugt und gestreamt. Es gibt Presets (Hügel,
  Alpen, Canyon, Mesa, Archipel, Fjorde) und Regler für Täler, Gipfel und Relief.
- **Sculpt-Pinsel**: heben, senken, glätten, ebnen, thermische Erosion, Regen-Erosion,
  Stempel (Kuppel, Krater, Gebirgszug …) und Carve für Täler.
- **Terrain-Texturen**: vier PBR-Layer, triplanar gemappt und nach Höhe und Hang
  gemischt. Dazu kommt ein Pinsel zum Bemalen von Hand.
- **Ferngebirge** bis zum Horizont.
- **Offenes Meer**: ein FFT-Ozean nach Tessendorf aus einem JONSWAP-Spektrum, eingestellt
  über Windgeschwindigkeit (mit Beaufort), Richtung und Fetch, dazu Dünung und
  Kabbeligkeit. Drei Kaskaden (953/117/15 m) rechnet ein Worker-Thread auf der CPU – was
  schwimmt, liest genau die gezeichnete Oberfläche, auch im Browser. Ringgitter bis 20 km,
  Normalen pro Pixel mit GGX-Glanz, Durchleuchten der Kämme, Schaum, wo Kämme brechen,
  Spiegelung und Brechung in einem Bruchteil der Bildgröße.
  - **Brandung**: eine Uferkarte aus dem Gelände lässt Wellen auflaufen und bei etwa 0,8
    der Tiefe brechen; sie laufen als Film den Strand hinauf und hinterlassen weißes Wasser.
  - **Wellen von Körpern**: eine gedämpfte Wellengleichung um das Auge – Kielwasser, Ringe,
    das V eines Boots.
  - **Komponenten**: *Buoyancy* (schwimmt auf den Ecken, stampft und rollt), *Wave Maker*,
    *Boat* (B übernimmt das Ruder, W/S Gas, A/D Ruder, Schraube, Kiel, Verfolgerkamera).
  - **Schiffe, auf denen man steht**: Buoyancy ohne dynamische Physics macht einen Rumpf,
    der die Wellen reitet – Ebene durch das Wasser unter der Wasserlinie, je eine gedämpfte
    Feder für Hub, Stampfen und Rollen, Perioden aus Tiefgang und Breite. Seine Teile
    kollidieren als mitfahrende Dreiecke, die Spielfigur fährt an Deck mit. Geprüft mit
    `platformcheck` und `oceancheck` (Linienschiff im Sturm: ±1,7 m, ±6,7°, ±5,8°).
  - **Segel im Wind** (*Sail*): jedes Tuchstück eines Modellteils ist dort festgemacht,
    wo es Rah, Stag oder Tau berührt; der Bauch atmet mit den Böen, Wellen laufen zur
    freien Kante. 43 000 Ecken posiert in 0,5 ms (`sailcheck`).
    Die Spielfigur schwimmt im tiefen Wasser (Strg taucht, Leertaste taucht auf).
  - **Gischt** von Brechern, Sturmschaum, Spritzer beim Aufprall, Bugspritzer – beleuchtet.
  - **Regen auf dem Wasser** aus jeder Entfernung: Tropfenringe nah, Dellen dahinter, in der
    Ferne ein matterer Spiegel mit wandernden Schauerbändern.
  - **Wasser-Panel** mit Presets (stiller Teich bis Sturm), Kompass und Wellenhöhe als Zahl;
    alte Szenen übersetzen ihre Wellenhöhe in einen Wind. Geprüft mit `oceancheck` und
    `watercheck`.
- **Flüsse und Bäche** entstehen aus Splines, samt Wasserfällen.
- **Vegetation**: Gras per GPU-Scatter in Tiles, Wälder nach Ökologie-Regeln bis zum
  Horizont, Impostors für die Ferne, Blumen, ein Pinsel zum Verstreuen von Objekten und
  Baumteile mit eigenen Materialien.
- **Baumgenerator**: baut Bäume und speichert sie als `.glb` im Projekt.
- **Bäume fallen und brennen** (`game.fellTree`, `game.burnTree`): ein umgefahrener Baum
  kippt auf seinem Fuß um, ein brennender bräunt, glüht, verliert das Laub und bleibt als
  schwarzer Stumpf stehen. Lichtungen im Spiel nehmen nur die Bäume aus den geladenen
  Kacheln, statt den Wald neu zu erzeugen (`treefellcheck`).
- **Belebte Landschaft**: Wind, Wildtiere, Herden, Vögel, Fische, Pollen und passende
  Umgebungsgeräusche.

## Straßen und Strecken

- **Straßen als Splines**, mit Kreuzungen, Brücken, Tunneln, Loopings, Querneigung,
  Unterführungen und Decals.
  - **Querschnitt wie eine echte Straße**: eine gewölbte Fahrbahn (Dachprofil, 2,5 % zum
    Rand), deren Asphaltkante in den Boden abrollt, statt über dem Gelände zu schweben, und
    aufgemalte Linien (gestrichelte Mittellinie 3/6 m im Ort, 6/12 m außerorts, Randlinien
    links und/oder rechts), die an jeder Kreuzung enden. Stadtstraßen und die Landstraßen
    des Weltgenerators bekommen das von selbst; im Road-Panel unter Crown, Edge roll und
    Lines (`roadcheck`).
  - **Straßentypen** (Road-Panel: Type): Landstraße, Stadtstraße, Dorfgasse und
    **Autobahn** belegen Breite, Querschnitt, Markierung und Gradiente vor. Die Autobahn
    nach RQ 31: zwei Fahrstreifen à 3,75 m je Richtung mit Standstreifen, 3,5 m
    Mittelstreifen mit Betonschutzwand (Step-Profil, 0,81 m, kollidiert), einseitiges
    Quergefälle 2,5 % vom Mittelstreifen nach außen, Leitlinien 6/12 m (15 cm) und
    Breitstrich-Randlinien (30 cm). Sie folgt nicht dem Gelände, sondern einer Gradiente
    mit höchstens 4 % (Kuppen und Wannen ausgerundet; Regler „Max grade“), Einschnitte
    und Dämme mit Böschung 1:1,5 („Side slopes“), Talbrücken auf zwei Stützen je Achse.
    Sie kreuzt keine Straße niveaugleich, und Pfeiler einer Brücke, die über eine andere
    Straße führt, bleiben von deren Fahrbahn weg. Bäume halten Abstand zur ganzen Breite,
    ohne dass Dorfgassen breiter freigeräumt werden. Einzeln einstellbar: Lanes, Lane
    width, Median, Median barrier, One direction only (eine Richtungsfahrbahn, wie echte
    Orte Autobahnen zeichnen).
- **Straßenrand wird automatisch abgeleitet**: Leitplanken, Bordsteine und Pfosten.
- **Weitere Spline-Geometrie**: Zaun, Mauer, Gleis. Dazu ein Designer für freistehende
  Brücken.
- **Level-Generator**: baut aus einem Seed eine ganze Rennszene (Landschaft, Rundkurs,
  Renn-Logik, Dekoration).

## Städte

- **Stadtgenerator** mit den Presets Dorf, Kleinstadt, Stadt, Metropole und Vorort.
  - Die Straßen werden echte Roads, die man danach weiter bearbeiten kann.
  - Die Blöcke sind in Zonen eingeteilt: vom Hochhauskern bis zum Einfamilienhaus, dazu
    ein Gewerbegebiet, Parks und öffentliche Gebäude (Rathaus, Kirche, Schule, Feuerwehr,
    Krankenhaus, Bahnhof, ein Kraftwerk mit Strommasten) – und zum Einkaufen und Ausgehen
    Supermarkt (Parkplatz mit Autos, Einkaufswagen, Pylon mit P), Kino (Leuchtschrift,
    Vordach, Schaukästen), Kaufhaus, Parkhaus und Hotel.
  - Befestigte Grundstücke (Tankstelle, Parkplätze, Schulhöfe, Hochhausvorplätze) bleiben
    frei von Gras und Blumen; die Gärten der Einfamilienhäuser behalten ihres.
  - **Dörfer** wachsen wie echte (Streets > Village lanes) statt im Raster, nach den
    Dorfformen Haufendorf, Straßendorf und Angerdorf: eine gewundene Hauptstraße mit
    Kirche am Kern, davon schräg abgehende Gassen mit Knicken, die in andere münden oder
    im Feld enden, Ober- und Untergasse, beim Anger die Straße um eine Wiese herum. Die
    Häuser stehen mal mit dem Giebel, mal mit der Traufe zur Gasse, im Kern dicht, nach
    außen lockerer; dazu Rathaus, Feuerwehr, Kindergarten, Bushaltestelle,
    Vorfahrtschilder an den Einmündungen und Laternen. Die Hauptstraße ist eine
    Ortsdurchfahrt: Gehweg mit Bordstein und Pflasterrinne auf der Häuserseite (im Kern
    auf beiden), Laternen darauf, Mittellinie und gegenüber am Grünstreifen eine
    Randlinie; die Gassen bleiben ohne Markierung, haben aber zwei Reihen
    Granitpflaster an beiden Rändern (Road-Panel: Edge setts).
  - **In Ortschaften steht kein Wald**: Die Ökologie (Ecology.hpp/ecology.glsl, auch in
    beiden Pfadtracern) kennt die Orte als offenes Land – kein Waldboden, kein Schatten
    auf dem Gras, nur einzelne Gartenbäume. Der Rasen ist gemäht: Dort ist der Boden
    selbst der Rasen (der Weltgenerator legt die Rasentextur `lawn_01` als Grund), zum
    Ortsrand hin wächst das Gras kürzer und lichter wieder zur Wiese (`grasscheck`).
    Rasen- und Pflastertextur malt ComfyUI: `tools/gen-ground-textures.py`.
  - **Leute aus einem Figurenpaket**: `tools/citizens-import.py "<Citizens PRO>" <Projekt>`
    macht aus den Figuren eines Unity-Crowd-Pakets (3ds-Max-Biped, Laufanimation als eigene
    FBX) laufende Figuren: Blender überträgt den Gang wie Unitys „Generic“-Rig (die lokalen
    Rotationen, auf den eigenen Knochenlängen, das Wippen und Wiegen des Körpers vom
    Wurzelknoten des Bipeds), bringt alles auf Meter und speichert je Figur ein GLB mit
    Texturen; dazu ein Prefab „Citizen …“. In der Stadt geht jede Figur im Tempo ihres
    Clips (±10 %), nicht im Tempo der Platzhalter. 22 ausgewählte Figuren
    (Männer, Frauen, Business, Sport, Omas, Kinder) brauchen 15 MB. Der Weltgenerator lässt
    alle „Citizen …“-Prefabs des Projekts auf den Gehwegen laufen, im Stadtgenerator gibt
    es dafür „Use the citizens“.
  - **Häuser mit Oberflächen**: Kratzputz an den Wänden, ein grauer Sockelputz, Dächer
    aus Frankfurter Pfannen in Reihen entlang der Traufe (gebaut aus einem Höhenfeld,
    die UVs pro Ecke: entlang der Traufe, den Hang hinauf), und rund um jedes Haus ein
    40 cm breiter Kiesstreifen auf dem Boden. Die Texturen sind grau und werden über
    die Tönung des Materials eingefärbt, so behält jedes Haus seine eigene Putz- und
    Dachfarbe (`housecheck`, `towncheck`). Auch die Häuser aus dem House-Panel tragen sie. Der Verkehr fährt auch auf den
    krummen Gassen (`trafficcheck`); `towncheck --village <bild.ppm> [seed] [form]`
    zeichnet ein Dorf.
- **Häuserschluchten** entlang der Strecken, abgeleitet aus Biom-Regeln.
- **Treppengenerator** (View > Construct > Stairs): gerade, viertel- und halbgewendelt (mit
  Podest oder Wendelstufen), Spindel- und Bogentreppe, links- oder rechtsläufig. Höhe
  eingeben, Steigungen und Auftritt ergeben sich aus der Schrittmaßregel; massiv, auf
  Laufplatte, Wangen, Mittelholm oder als Kragarmstufen aus der Wand; Geländer mit
  Pfosten, Stäben, Glas oder Brüstung, Wände innen/außen, sieben Materiallooks und zwölf
  Vorlagen vom Keller bis zur Prunktreppe. Grundriss und Abwicklung zeichnen sich live,
  dazu die Kennzahlen (2R + G, Steigung, Lauflänge, Kopfhöhe bei der Spindel). Die Treppe
  ist begehbar (Collider), lässt sich später wieder öffnen und als Prefab speichern;
  geprüft mit `staircheck`, das Panel mit `stairpanelcheck`.
- **Straßendetails**: Gehwege, Straßenschilder in DIN 1451 (auch mit echten Frankfurter
  Namen), Ampeln nach deutschem Ablauf, Bushaltestellen und Laternen, die bei Dämmerung
  angehen. Dazu:
  - **Hausnummern** an jeder Haustür (blaues Emailleschild), je Straße hochgezählt,
    ungerade auf der einen, gerade auf der anderen Seite – dieselben Adressen, die die
    Stadtbewohner (`game.townPlaces`) benutzen. Die Haustüren sind jetzt geschlossen.
  - **Ladenschilder** über den Erdgeschossen im Zentrum und an der Hauptstraße
    („Bäckerei Schulz“, „Apotheke“ …), nachts leuchtend.
  - **Verkehrszeichen**: Vorfahrtstraße / Vorfahrt gewähren / Stop an Kreuzungen ohne
    Ampel (Alleen und Hauptstraße haben Vorfahrt, im Wohngebiet rechts vor links),
    Ortstafel mit dem Stadtnamen an jeder Ortseinfahrt (Rückseite: Ortsende),
    Zebrastreifen mit Schildern vor Schulen und Kindergärten.
  - **Werbung**: Litfaßsäulen an Ecken, Plakatwände auf leeren Grundstücken.
  - **Mülleimer** an Laternen und Bushaltestellen, **Gullideckel** auf der Fahrbahn und
    Straßenabläufe am Bordstein.
  Alles einzeln abschaltbar (Town generator > Look), geprüft mit `towncheck` („Street
  details“); `towncheck --where <szene>` sagt, wo was steht.
- **Verkehr**: Autos fahren nach dem Intelligent Driver Model, halten an Ampeln, Busse
  halten an den Stationen, Fußgänger laufen als Prefabs. Nahe beim Spieler bekommen die
  Autos echte Physik, es gibt Unfälle, und Wracks blockieren die Spur.
- **Nachts in der Stadt**: Standard-Straßenlaternen an jeder gepflasterten Straße, auch
  ohne Laternen-Prefab (Mast, Ausleger, Leuchte; warmes Licht ab der Dämmerung, die
  nächsten werfen Schatten). Die Autos des Stadtverkehrs haben Scheinwerfer und Rücklichter
  (nachts an), Bremslichter (beim Bremsen und im Stand) und Blinker vor dem Abbiegen –
  Platzhalter wie Prefab-Autos, deren Lampen auf der echten Front und dem Heck sitzen. Die
  Häuser haben nachts leicht beleuchtete Fenster, warm oder gedämpft, pro Haus anders
  verteilt (Anteil: windowLit der Stadt); die Fenster der Hochhäuser, Blocks und
  öffentlichen Gebäude leuchten erst mit der Dunkelheit richtig.
- **Straßenbahn**: Ein Spline mit dem Preset „Tram track“ wird in die Straßen eingelassen –
  wo er auf einer Straße liegt, liegen die Rillenschienen bündig in einem Pflasterband
  auf dem Asphalt (in Straßenhöhe, auch über Brücken), ohne Schwellen; daneben ein
  Gleis auf Schwellen. Punkte rasten auf die Straßenmitte ein. Doppelgleis, das an jedem
  offenen Ende zu einem Stumpfgleis zusammenläuft, Oberleitung an Masten am Bordstein,
  Haltestellenschilder. Darauf fahren Straßenbahnen (drei Glieder, Führerstand an beiden
  Enden): halten an jeder Haltestelle, wechseln an der Endstelle den Führerstand, bremsen
  in Kurven, vor Autos, Leuten und der Bahn davor; die Autos bremsen für die Bahn und
  reihen sich hinter ihr ein. Die Bahn hat Vorrang: der Gleisabschnitt vor ihr ist für die
  Autos gesperrt (sie warten an der Haltelinie, statt vor ihr einzubiegen), und wer schon
  darin steht, räumt ihn. Autos fahren außerdem nur in eine Kreuzung, wenn dahinter Platz
  ist – niemand bleibt mehr auf Kreuzung oder Gleis stehen. Anzahl, Tempo,
  Haltestellenabstand und Haltezeit im Spline-Panel. Geprüft mit `tramcheck` und
  `trafficcheck` („Trams among the traffic“: zehn Minuten Bahn und Stadtverkehr zusammen).
- **In der Straßenbahn**: Die Wagen sind innen hohl – Niederflurboden, Sitzbänke in
  Vis-à-vis-Gruppen mit freiem Mittelgang, gelbe Haltestangen, Lichtleisten (nachts
  leuchtend, dazu ein Licht pro Wagen der nächsten Bahn), Fenster zum Durchsehen,
  Faltenbalg-Übergang zum nächsten Wagen und ein abgeschlossener Führerstand.
  Schiebetüren öffnen an der Haltestelle auf der Seite, an der das Schild steht, und
  schließen vor der Abfahrt; wer in der Tür steht, hält sie offen. Im Play ist jeder
  Wagen eine bewegte Plattform in der Physik (Boden, Wände, Sitze, Türflügel): die
  Spielfigur steigt an der Haltestelle ein, geht durch den Gang bis in den nächsten
  Wagen und fährt mit – Figuren auf jedem kinematischen Körper werden mitgenommen
  und mitgedreht (`game.moveCharacter` liefert die Drehung als sechsten Wert).
  Stadtbewohner nehmen die Bahn: wer an einer Haltestelle mit Gehweg in der Nähe
  vorbeikommt, wartet manchmal am Bahnsteig, steigt ein, fährt ein paar Stationen
  stehend mit und steigt an einer Haltestelle mit Gehweg wieder aus (an der Endstelle
  alle); Autos halten für Leute, die zwischen Gehweg und Bahn die Straße queren.
  Geprüft mit `tramcheck` („Doors“, „Getting on“: echte Kapsel in echten Wagenkörpern)
  und `trafficcheck` („People riding the trams“).
- **Zu Fuß durch die Stadt**: Die Gehwege aller Blöcke sind an den Ecken über Überwege
  zu einem Netz verbunden (immer gerade über eine Straße, nie diagonal über eine
  Kreuzung). Jeder Ort hat einen Namen: öffentliche Gebäude, Parks, Bushaltestellen und
  jedes Haus mit Straße und Hausnummer (ungerade links, gerade rechts). In Lua:
  `game.townPlaces`, `game.townPath`, `game.streetAt`.

## Himmel, Wetter, Licht

- **Tag und Nacht**, volumetrische Wolken, ein Wolken-Layer-Stack (eine Ebene pro
  Wolkentyp) und Wolkenschatten.
- **Die Sonne eines Orts** (View > World > Advanced nature, „Where on Earth“; im
  Weltgenerator unter „Sun“): Breiten- und Längengrad, Zeitzone mit Sommerzeit und Datum,
  dazu eine Liste von Orten von Frankfurt bis Tromsø und Kapstadt. Die Uhr ist dann die
  Uhr an diesem Ort, der Sonnenstand folgt den NOAA-Formeln (Zeitgleichung, Deklination)
  auf die Minute genau – Frankfurt am 21. Juni: höchster Stand 13:27 MESZ mit 63°,
  Aufgang 5:15, Untergang 21:39; im Süden steht die Mittagssonne im Norden, in Tromsø
  geht sie nicht unter. Die Berge werfen ihren Schatten danach. Szenen von vorher behalten
  ihre alte Sonne, bis man einen Ort setzt.
- **Ein einziger Wetterwert von 0 bis 1** steuert Wolken, Nebel, Wellen, Blitze, Regen
  und die Wetter-Sounds. Dazu gibt es Wetter-Presets.
  Skripte lassen das Wetter per `game.weather` langsam in ein Preset übergehen, die Uhr
  läuft dabei vorwärts mit (aus einer Regennacht durch die Dämmerung in einen sonnigen Tag).
- **Auflösen**: `game.dissolve` lässt Objekte in einem Rauschmuster mit glühenden Rändern
  zerfallen, ihre Schatten zerfallen mit – oder Würfel für Würfel mit leuchtenden Kanten, auf
  Wunsch entlang einer Front, die von einem Punkt aus nach innen oder außen läuft.
- **Nebel**: Höhennebel mit Luftperspektive, Dunst, der sich nach der Bewölkung färbt,
  und platzierbare Nebel-Volumen mit Lichtstrahlen: von der Sonne und von Spots, deren
  Kegel im Dunst stehen, geschnitten von den Schatten der Spots, die welche werfen.
- **Modelle aus Blender abgleichen**: als Hierarchie importierte Modelle (ein Objekt pro Teil)
  finden ihre Teile über den Namen. Nach erneutem Export aus Blender übernimmt die Szene
  beim Laden (oder per *Scene → Reload Models from Disk*) verschobene, skalierte, neue und
  gelöschte Objekte; was im Editor eingestellt wurde, bleibt (Dreiwege-Abgleich über die
  zuletzt gelesene Lage jedes Teils).
- **Licht**: Sonne mit Kaskadenschatten, Punktlichter (16 aktiv) und Spots (8 aktiv), davon
  8 mit Schatten: Spots mit *Cast shadows* nehmen die Plätze, die die Punktlichter frei
  lassen, und zeichnen nur die Würfelseiten und was in ihrem Kegel steht (ihr eigenes
  Gehäuse nicht). HDRI-Beleuchtung und ein gebackenes Lichtproben-Gitter, wahlweise nur in
  einem Kasten (*Only inside a box*, mit der Szene gespeichert): ein paar Räume bekommen so
  halbmeterfeine Proben statt grober über alles, was die Szene sonst noch hält. Licht bleibt
  auf seiner Seite der Wand: jede Probe weiß, wie weit sie entlang der Achsen sieht, und eine
  Fläche mischt nur die Proben, die sie sehen (kein heller Streifen mehr oben an den Wänden
  unter einem Dach, kein Himmel durch die Wand); der Bake glättet das Rauschen über sichtbare
  Nachbarn, und das Probenbudget vergrößert die Zellen in allen Achsen gleich.
  Lampen-Schatten sind gecacht: was stillsteht, zeichnet eine Lampe einmal; pro Frame kommt
  nur hinzu, was sich bewegt (laufende Figuren, Türen), und still ist erst, was ein paar
  Frames stillsteht. Wechselt eine Lampe ihren Schattenplatz, blendet ihr Schatten vorher
  weich aus. Steht die Sonne unter dem Horizont, zeichnet sie keine Kaskaden.
  Die Schatten der Lampen und Spots sind weich wie unter einer echten Birne: scharf, wo
  etwas auf dem Boden steht, breiter mit dem Abstand zwischen Werfendem und Fläche (erst
  ein paar Blicke, wie weit weg die Werfer sind, dann eine Scheibe von Blicken so breit
  wie der Halbschatten, je Pixel und Bild gedreht, damit TAA glättet). Jeder Blick
  vergleicht mit der Ebene der Fläche selbst, so beschattet sich ein flach gesehener
  Boden nicht selbst.

## Rendering

- **Raketenabgas** (Komponenten *Rocket Engine*, *Exhaust Vent*, *Flame Trench*): Flammen
  und Startwolken als echtes Volumen. Eine Simulation von Ballen („Puffs“) lässt das Abgas
  dort entstehen, wo der Strahl auftrifft — aus den Enden eines Flammengrabens, über die
  Kante eines Startdecks, als Dampf rings um die Plattform, als Säule am Himmel —, die
  Ballen bremsen in der Luft, schwellen an und steigen heiß auf; kalter Sauerstoff-Dampf
  sinkt am Rumpf hinab. Compute-Shader verteilen sie Bild für Bild in drei 3D-Gitter (fein
  über dem Startplatz, fein mit dem Fahrzeug mitfliegend über der jungen Säule, grob für den
  Rest) und rechnen für jedes Voxel vor, wie tief es von
  Sonne, Himmel und Flamme aus in der Wolke liegt; der Raymarch formt jede Wölbung exakt
  aus ihren Puffs mit Worley-Blumenkohl im Rahmen des jeweiligen Puffs, beleuchtet sie mit
  mehrfacher Streuung (orange von innen durch die Flammen, glühend wo das Abgas noch heiß
  ist) und integriert die Flammen als emittierende Kegel mit Mach-Diamanten in denselben
  Durchgang — Rauch vor der Flamme verdeckt sie. Schub, Farbe und Länge stellt ein Skript
  per `game.setComponent`, das Aussehen per `game.exhaustLook`. Beispiel: das Projekt
  *LIFTOFF* (ein Schwerlast-Start an der Küste mit Kamerafahrt, Countdown und Ton).
- **Kamerarelativ**: Vertices, Bewegungsvektoren und die TAA rechnen relativ zur Kamera
  (`camrel.glsl`, `fitzel::RelCamera`), Normalmaps und Terrain-Ebenen nehmen ihre
  Bildschirm-Ableitungen von der kamerarelativen Position. Auch 15 km vom Ursprung
  zittert und flimmert nichts mehr, und normalgemappte Flächen glitzern nicht; vorher
  wackelte nahe Geometrie dort um Pixel und die TAA verwischte.
- **Nachbearbeitung und Effekte**: HDR, Bloom, God Rays, Lens Flare, ACES und AgX, Color
  Grading, SSAO, SSR, TAA, GGX, Kontaktschatten – alles in einem Panel *Post processing*,
  jeder Abschnitt mit eigenem Schalter, mit der Szene gespeichert; der Post-FX-Knopf in der
  Ansicht schaltet ihn für die schlichten Modi ab.
- **Comic-Look** als Post-Effekt: Tusche aus der Tiefe (Falten, Silhouetten), Cel-Bänder,
  ein Punktraster im Dunkeln; das HUD bleibt unberührt, Skripte schalten ihn mit
  `game.setComic`.
- **Tilt-Shift** als Post-Effekt: ein scharfes Band (Lage, Breite, Übergang, Winkel), der
  Rest weich im HDR-Bild geblurrt, dazu Spielzeugfarben -- die Stadt von oben wird zur
  Modelleisenbahn. Ersetzt die Tiefenschärfe, solange er an ist; Skripte schalten ihn mit
  `game.setTiltShift(an, position)`.
- **Flüssigkeit auf der Linse** (`game.lensSplash`): Spritzer, durch die man die Welt
  gebrochen und unscharf sieht, Tropfen, die ruckweise die Scheibe hinunterlaufen und
  Spuren ziehen, nasses trocknet zu Flecken, die Linse wird immer dreckiger; Farbe frei
  (Blut, Wasser, Schlamm). Ein **Scheibenwischer** (`game.lensWipe`) räumt den Sektor frei,
  den sein Blatt überstreicht – Frame für Frame, wie über eine Autoscheibe.
- **Grafikeinstellungen des Spielers** (F9) gelten nur im Play; der Editor zeigt die
  Szene, wie sie gebaut ist.
- **Viele Lampen**: über 16 Punktlichter zeichnet der Renderer die für die Kamera
  wichtigsten, weich überblendet; acht werfen Schatten aus einem Cache.
- **Nichts flimmert in Bewegung**: stabile Kaskaden, SSAO-Normalen über drei Texel,
  Kontaktschatten und SSR aus der Pose des letzten Frames.
- **Scharfe Sonnenschatten nah an der Kamera**: die erste Kaskade reicht bis etwa 20 m
  (Cascade split 0,9; Szenen mit dem alten Standard 0,65 bekommen beim Laden den neuen),
  ein Schatten setzt am Gegenstand an statt eine Handbreit daneben. Der Filter der
  Sonnenschatten ist ein glatter 16-Tap-Hardwarefilter (Shadow-Sampler, ein Zelt über
  sieben Texel): weiche Halbschatten ohne Rauschen, auch ohne TAA. Das Rauschen, mit dem
  Kontaktschatten, SSR und SSAO abtasten, wechselt mit TAA jedes Bild und wird zu einem
  glatten Verlauf gemittelt statt als feine Schraffur stehen zu bleiben; die SSAO liegt
  dafür schon vor dem TAA im Bild.
- **Himmelslicht**: Der lebende Himmel (Wolken, Dämmerung, Sterne) wird alle paar hundert
  Millisekunden in einen kleinen Würfel gerendert, unter dem Horizont der Boden eingesetzt,
  und daraus Umgebungslicht und -spiegelung gefaltet (*Environment > Sky light*). Was zum
  Himmel zeigt, wird himmelblau, was nach unten zeigt, nimmt den Bodenreflex, und jede
  Fläche spiegelt den Himmel an ihrem Rand. Tagsüber so hell, wie der Himmel neben dieser
  Sonne wirklich ist (vorher fünfmal dunkler, Schatten fast schwarz), nachts das
  abgestimmte Mondlicht der Szene. Light Grids gehen weiter vor; HDRIs ersetzen es.
- **Energieerhaltung**: Diffus und Spiegelung teilen sich das Umgebungslicht, raue Metalle
  bekommen ihre Mehrfachstreuung zurück (nicht mehr zu dunkel).
- **Wasserspiegelung in HDR**: Reflexion und Refraktion des Sees sind 16-Bit-Gleitkomma;
  der Sonnenglanz im Wasser ist so hell wie die Sonne, dunkle Partien zeigen keine Stufen.
- **Eigene Shader** für Materialien und Post-Processing, als GLSL oder als Node-Graph, im
  *Shader Editor* (View > World) mit Live-Vorschau des echten Renderers, Fehlern an der
  Zeile, Vervollständigung, 63 Knoten und Vorlagen (Lava, Hologramm, Moosfels, Abbrennen;
  Nebel, Tusche-Outline, Pixel-Art, chromatische Aberration …). Material-Shader laufen in
  `lit.frag` mit: Schatten, Himmelslicht, Spiegelungen, Nebel und Regen bleiben.
  Post-Shader vor oder nach dem Tonemapping, als Stack je Szene. OpenGL und Vulkan.
  Skripte stellen die Parameter live: `game.postShader(name, {…})` für einen Post-Shader
  des Stapels, `game.setMaterialProps(m, {shaderValues = {…}})` für den Shader eines
  Materials — Blitze, Aberration, Zoom-Blur und pulsierende Fassaden im Takt (Beispiel:
  die Demo *.konstrukt*).
  Siehe [custom-shaders.md](custom-shaders.md).
- **Ansichten**: orthografisch per Num 5, mehrere Shading-Modi und bis zu vier 3D-Ansichten
  nebeneinander, jede mit eigener Kamera, Shading und Post FX.
- **Offline-Pfadtracer**: Tiefenschärfe, weiche Sonne, Speichern als EXR, Wälder mit über
  100.000 Bäumen per Instancing. Zusätzlich eine Vorschau mit dem GPU-Tracer im
  Viewport.
- **Strahl, die Szenensprache des Pfadtracers**: Szenen als Text wie bei POV-Ray, aber mit
  Funktionen, Closures und Ausdrücken überall. Exakte Körper (Kugel, Box, unendliche Ebene,
  Zylinder, Kegel, Torus, Isoflächen) und CSG (union, merge, intersection, difference);
  Muster, Rauigkeit, Metall, Leuchten und Bump-Maps als Funktionen des Punktes, für den
  Tracer in Bytecode übersetzt. Fenster mit Live-Vorschau (View > Presentation > Strahl),
  Kommandozeile `strahl`, Animation über `time`, acht Beispiele. Referenz:
  [strahl.md](strahl.md).
- **POV-Ray-Szenen importieren**: `.pov` mit ihren `.inc`-Dateien (auch POV-Rays eigenen:
  `colors.inc`, `textures.inc`, `functions.inc` …) im Strahl-Fenster oder mit `strahl
  szene.pov`. Direktiven, Makros und Schleifen laufen wie dort; heraus kommt ein lesbares
  Strahl-Skript mit denselben Körpern, Mustern, Texturen, Lichtern und der Kamera. Eine
  `.inc` allein wird eine Bibliothek zum `import`.
- **Performance**: Frustum-Culling, Occlusion Queries, Profiler mit Frame-Trace auf F4
  und GPU-Timer. Uniforms werden nur hochgeladen, wenn sie sich ändern, Programme nur
  gewechselt, wenn nötig (Roads-Szene: 41 → 62 fps); Terrain-Chunks teilen sich ihre
  Indexpuffer.
- **Occlusion Culling**: ohne Bake und ohne Occluder-Authoring. Jede Ansicht liest ihre eigene Tiefe
  verkleinert zurück, schiebt sie auf die aktuelle Kamera und lässt Objekte, Bäume und Gras weg, die
  dahinter liegen; Bewegtes zählt nicht als Verdecker, Schatten und Spiegel behalten alles. Regelt sich
  in offener Landschaft selbst herunter. Schalter im Stats-Fenster, `FITZEL_OCCLUSION=0` startet ohne,
  `FITZEL_OCCLUSION_AUDIT=1` meldet, was fälschlich versteckt wurde; `occlusioncheck` vergleicht Bilder.

## Modellieren (Blender-Stil)

- **Modelling-Modus mit Tab**, Blender-Tasten und den Ebenen Vertex, Edge und Face.
- **Werkzeuge**: Extrude, Bevel, Inset, Loop Cut, Merge/Weld, Dissolve, Spin,
  Duplizieren (in einer Reihe oder entlang eines Splines). Dazu
  **Join** (Strg+J: gewählte Meshes und Grundformen werden eines, Materialien inklusive),
  **Connect path** (ein gerader Schnitt durch alle Flächen zwischen zwei Ecken) und
  **Merge by distance** auf dem ganzen Mesh.
- **Materialien pro Fläche**. Alle Grundformen lassen sich bearbeiten.
- **UV-Editor wie in Blender** (View > Objects > UV editor): echte UV-Koordinaten pro
  Flächen-Ecke (Loop), Auswahl von Ecken, Kanten, Flächen und Inseln mit klebriger Auswahl,
  G/R/S modal mit Achsensperre, Einrasten und getippten Werten (ohne Ziehen), Rahmen per
  Klick – Klick, Undo. **Unwrap** konform (LSCM) entlang von **Nähten** (im Kantenmodus
  Strg+E, rot gezeichnet), mit angehefteten Ecken; **Smart UV Project**, Cube-, Cylinder-,
  Sphere-Projektion, Projektion in Metern, Reset; Inseln packen, Dichte angleichen, spiegeln,
  ausrichten, zusammenführen, auf Texel einrasten; Nähte aus Inseln oder scharfen Kanten;
  Dehnungsanzeige. Unterteilen, Loop Cut, Inset, Kante teilen/auflösen, Normalen drehen,
  Solidify und Speichern behalten die UVs; ältere Szenen laden unverändert. **Extrudieren
  korrigiert die UVs selbst**: die neuen Wände klappen von der Kante des Deckels nach außen,
  so hoch wie in Metern; nochmal extrudiert rücken die alten Wände nach außen, die Textur läuft
  über alle Stufen durch; Inset-Ränder bekommen genau ihr Stück Textur.
- **Modifier-Stack**: Subdivision Surface, Decimate, Wireframe, Array, Solidify. Auf
  einer Grundform (Kasten, Kugel, Zylinder) wirkt er sofort – sie wird im selben Schritt
  zu einem Mesh genau ihrer Größe.
- **Mesh-Paint**: Terrain-Layer auf Objekte malen. Dazu 3D-Cursor und Snapping.
- **Prozedurale Objekte (Mini-Houdini)**: View > Objects > Procedural. Ein Knoten-Graph
  aus Formen (Box, Zylinder, Tube/Kegel, Kugel, Torus, Grid), Kopien (radial, in Reihe, auf
  Punkte), Kombinieren (Merge, Transform, Mirror), Details (Panels, Extrude, Lattice,
  Thicken, Subdivide, Delete faces) und Material pro Flächenauswahl wird bei jeder
  Änderung in ein normales Mesh gekocht. Vorlagen „Ring station“ und „Modular
  station“, „Fuel depot“. Dazu 2D-Formen und Kurven (Circle, Rectangle, Curve mit
  Punktliste, Resample), Sweep (Profil entlang Kurve: Rohre, Gänge), Revolve (Drehkörper:
  Tanks, Kuppeln), Spin wie in Blender (Flächen werden Körper, Linien Flächen, um eine
  Achse durch ein frei wählbares Zentrum in Schritten gedreht; mit Rise eine Schraube oder
  Wendelrampe, volle Drehung ohne Rise schließt sich ohne Enden), **SVG** (eine Vektor-
  zeichnung als Kurven oder, *Filled*, als Flächen mit Löchern nach ihrer Füllregel; path,
  Grundformen, Gruppen-Transformationen, `<style>`-Klassen, `<use>`; auf Meter skaliert,
  flach oder aufrecht; Vorlage „Extruded SVG“), Extrude auch für Linien (offene Linie wird Wand, geschlossene ein Mantel; Achse wählbar) sowie Punktauswahl als Filterkette (Select points nach Box, Kugel,
  Richtung, jedem n-ten, Zufall; ersetzen/hinzufügen/abziehen/schneiden; Box und Kugel stehen sichtbar
  in der Szene, mit Handles für Mitte, Flächen bzw. Radius -- Shift zieht die Gegenseite mit; Delete points;
  Mesh to points macht aus Flächen lose Punkte: Ecken, Flächenmitten oder gleichmäßig
  über die Fläche gestreut, jeweils mit der Flächennormale zum Aufstellen der Kopien);
  die Auswahl steuert Copy onto points, Transform und den Flächenfilter. Kurven und
  ausgewählte Punkte werden im Viewport eingezeichnet. Die Punkte einer Curve haben
  dort Griffe: ziehen (in der Ebene, in der die Kurve liegt, mit Strg senkrecht dazu,
  auf 0,1 m gerastert), „+“ auf einem Teilstück setzt einen Punkt dazwischen, ziehfrei
  schieben Pfeiltasten und Bild↑/↓ den gewählten Punkt, Entf nimmt ihn heraus. Die
  Griffe bleiben, wenn ein Knoten weiter unten gewählt ist (Sweep, Revolve, der Output):
  jede Curve, die dort als Ganzes ankommt, zeigt ihre Punkte dort, wo sie landet --
  durch Transform, die erste Kopie einer Reihe oder eines Kreises und Mirror hindurch;
  das Profil eines Sweep und die Form, die Copy onto points verteilt, zeigen keine.
  Prefab-Knoten setzen Prefabs des Projekts als echte Objekte unter das prozedurale
  Objekt (verschieb-, kopier- und auf Punkte setzbar; Undo schließt sie ein).
  **Realize** schmilzt sie stattdessen in das Mesh ein (ein Objekt statt vieler, jede Fläche
  im Material ihres Teils, gespiegelte Kopien richtig gewendet); Prefabs mit Modell, Licht
  oder Skript bleiben Objekte. **Bake to mesh** (im Fenster und auf der Inspector-Karte)
  fixiert das Objekt: es behält sein Mesh, der Graph geht, gesetzte Prefabs bleiben normale
  Objekte – ein Undo-Schritt.
  Knoten wählt man per Klick, Shift+Klick oder Rahmen (A alle, Alt+A keine) und
  verschiebt sie gemeinsam; ein freier Knoten mit einem Eingang, über einem Draht
  abgelegt (gezogen, per Move oder aus dem Add-Menü), wird genau dazwischen verdrahtet
  (der Draht leuchtet vorher auf); Entf löscht Knoten, nie Szenen-Objekte; Shift+A bzw.
  Rechtsklick öffnet das Add-Menü mit Suche an der Mausposition, Rechtsklick auf einen
  Knoten dessen Menü; mittlere Maustaste schwenkt.
  **Parameter und Ausdrücke (wie Houdinis Type Properties):** ein Objekt hat eigene
  Regler – Float, Integer, Toggle, Vector, Menü, Text, Material, Prefab, dazu Überschriften
  und Trennlinien, in Ordnern, mit Bereich, Schrittweite, Tooltip und „Hide/Grey when“
  (Ausdruck wie `!beacons_on`). Sie stehen auf der Seite **Parameters** des Fensters
  und auf der Inspector-Karte des Objekts; „Edit interface“ ordnet, benennt um (Ausdrücke
  ziehen mit), ändert die Art und zeigt, wer einem Parameter folgt. Ein Klick auf den
  Namen einer Knoten-Einstellung: **Promote to parameter**, einem Parameter folgen,
  einen Ausdruck schreiben oder den Wert behalten. Ausdrücke rechnen mit Parametern
  und Einstellungen anderer Knoten (`ring_radius - ring_width / 2 - hub.radius`,
  `ch("../hub/length")`, Vektoren als `.x/.y/.z`), Operatoren inkl. Vergleich, `&&`,
  `?:`, Funktionen wie `sin` (Grad), `fit`, `clamp`, `rand`, `if`; Texte füllen `$name`
  bzw. `${formel}` ein (ein Material für viele Knoten: `$hull`). Werte halten sich an den
  Bereich der Einstellung, Fehler und Schleifen stehen am Knoten, das Feld wird grün
  bzw. rot. Ein gelöschter Parameter hinterlässt seinen Wert. Die „Ring station“ zeigt
  es: Ringradius, -breite, Speichenzahl, Leuchten und Rumpffarbe als Regler, die Speichen
  reichen per Ausdruck immer von der Nabe bis zum Ring.
  **Gebäude und Brücken:** Facade teilt Wände in Geschosse und Achsen, setzt Fenster mit
  Laibung und Rahmen zurück, im Erdgeschoss wahlweise Tür, Schaufenster oder nichts, dazu
  Gesimse je Geschoss (eigene Materialien für Glas, Rahmen, Türen, Gesimse; Rücksprünge
  oben bekommen keine Türen). Roof setzt Flach- (mit Attika), Sattel-, Walm-, Zelt- oder
  Pultdach mit Neigung und Dachüberstand auf die Deckflächen (Walm für jeden konvexen
  Grundriss). Arch ist eine Wand mit Bogenöffnung (rund, elliptisch, spitz, Parabel) für
  Arkaden, Viadukte, Tore, Brückenpylone; Arch curve dieselbe Form als Linie, mit
  negativem Stich ein durchhängendes Tragseil. Offset versetzt Linien seitlich (Deckkanten,
  zweites Seil), Drop lines lotet von Punkten auf darunterliegende Flächen oder eine Höhe
  (Pfeiler, Stützen, Hänger), Railing baut Geländer (Pfosten, Holme, Stäbe oder Paneele),
  Truss Fachwerkträger (Warren, Pratt, Howe, X; zweiseitig mit Querträgern oder einseitig
  als Dachbinder). Vorlagen „Town house“, „Office tower“, „Arch bridge“, „Suspension
  bridge“, „Truss bridge“. Konkave Flächen (L-Grundriss) gehen trianguliert an den Renderer.
  **Ausstattung von Gebäuden:** Räume sind im Graph geschlossene Linien auf dem Boden mit
  einer Raumart (Wohnen, Küche, Bad, Laden …), dazu Markierungen für Türen, Fenster, Treppe
  und niedrige Dachschrägen; sie laufen durch Merge und Transform mit. **Floor plan** macht
  aus Haustyp und Raumprogramm (`kitchen 14, living 30 | bedroom, bath`) das begehbare Haus
  des House-Panels samt Räumen. **Rooms** macht einen Facade-Block hohl: Decken, Böden,
  Innenseite der Außenwände mit durchbrochenen Fenstern, Trennwände mit Türen, Flur, U-Treppe
  zwischen den Geschossen, offene Haustür; Nutzung Wohnungen oder Büros, im Erdgeschoss
  wahlweise Läden. Facade liefert dafür ihre Geschosse und Öffnungen (abschaltbar: „Mark for
  Rooms“) und kennt zusätzlich „Schaufenster und Tür“. Andere konvexe Grundrisse bekommen je
  Geschoss einen offenen Raum ohne Treppe. **Furnish** stellt in jeden Raum die passenden
  Möbel aus den Furniture-Knoten, auch in ein von Hand gezeichnetes, ungefülltes Rectangle:
  je Raumart eine Liste von Gruppen in Reihenfolge der Wichtigkeit (Bett mit Nachttischen,
  Schrank, Kommode), jede in mehreren Größen, mit Wünschen wie „an die Wand“, „in die Mitte“,
  „unters Fenster“. Tatsächlich gemessen wird die gekochte Geometrie; eine Gruppe steht nur, wo
  sie im Raum bleibt, nichts anderes verstellt, Türschwung und Treppe frei lässt, nicht höher
  als die Brüstung vor einem Fenster steht und noch ein Weg von der Tür überall hinführt. Was
  nicht passt, entfällt; gleicher Seed, gleiches Zimmer. Einstellbar: Anteil der möblierten
  Räume, Kleinkram (Bücher) an/aus, Deckenlampe, je Raum ein Licht-Prefab, 19 Materialien.
  Neu als Möbel: **Sanitary** (WC, Waschtisch auf Säule, Unterschrank oder an der Wand, Wanne,
  Dusche) und **Appliance** (Kühlschrank, Herd, Waschmaschine, Haube, Spüle). Vorlagen
  „Furnished house“ und „Furnished town house“.
  **Felsen und Noise:** **Icosphere** (Kugel aus gleich großen Dreiecken, ohne Pole),
  **Noise** (wie Houdinis Mountain: Punkte entlang der Normalen, nach oben oder in alle
  Richtungen verschoben, fraktal mit Oktaven, Roughness, Lacunarity, Warp und Offset; Perlin,
  Ridged, Billow, Cells, Cracks, Value; nur die gewählten Punkte, wenn vorher ausgewählt;
  Ecken an derselben Stelle bewegen sich gemeinsam, nichts reißt auf), **Smooth** (Laplace
  oder Taubin mit erhaltener Größe, offene Ränder bleiben), **Facets** (zufällige ebene
  Bruchflächen, je Stück eigene, mit Unebenheit und flacher Standfläche), Select points
  **By: Noise** (Flecken über einer Schwelle) und Copy onto points mit **Scale variation**.
  **Rock texture** gibt jeder Fläche eigene UVs und malt Farbe, Normal- und ORM-Map aus der
  3D-Lage jedes Texels – nahtlos über die Inseln, mit Wissen über die Form: Kanten
  abgerieben, Dreck in Mulden und am Fuß, Regenschlieren, Flechten (gelappte Flecken mit
  dunklem Rand, grau-grün, selten orange) wo der Himmel hinsieht, Moos oben und in Senken;
  Granit (Kristalle), Sandstein (Schichten), Kalkstein (Lösungsnarben), Basalt (Blasen),
  Schiefer (dünne, schräge Lagen), dazu Risse und Körnung. Mehrkernig, gecacht (ein
  1024er-Findling in ~90 ms). Der Editor macht daraus ein Material des Objekts, lädt die
  Maps sofort auf die GPU (ein Regler ändert den Fels live) und schreibt sie in einer Pause
  im Hintergrund als PNG nach `textures/procedural/`; Kopien teilen sich das Material, bis
  eine geändert wird, Undo malt zurück, und eine Notiz neben den Dateien erkennt beim Öffnen,
  wenn sie nicht zur Szene passen. Vorlagen „Boulder“ und „Rock pile“.
  Verdrahtet wird von Hand (Ziehen von Punkt zu Punkt oder zwei Klicks);
  die Knoten ordnen sich selbst an, bis man einen verschiebt (Ziehen mit Raster oder
  „Move“ + Klick), „Arrange“ ordnet neu. Zahlen per Stepper oder getippt.

## Parametrisch konstruieren (Fusion-Stil)

- **Parametric design** (View > 3D Print, Add-Menü „Parametric part“): Teile in Millimetern
  wie in Fusion 360 – eine Timeline aus Features (Sketch, Extrude, Revolve, Box, Cylinder,
  Sphere, Torus, Hole, Shell, Pattern, Mirror) mit Rollback-Marker, Unterdrücken und
  Umsortieren; jedes Feature macht einen neuen Körper oder vereinigt, schneidet,
  verschneidet. Jedes Feld ist ein Ausdruck mit Einheiten über eine Parametertabelle
  (`Width / 2 + 3 mm`), dazu **Varianten** (M3/M4, klein/groß), umschaltbar mit einem Klick
  und auf einmal als 3MF geschrieben. Volumen und Gewicht im gewählten Filament.
  Alle Knöpfe sind Bilder mit Tooltip (Fusions Bilder, auch die Constraint-Glyphen in der
  Skizze), Timeline als Feature-Bilder mit ziehbarem Rollback-Marker und Rechtsklick-Menü;
  schmal angedockt liegt die Ansicht über den Eigenschaften.
- **In der Szene:** Das Fenster bearbeitet das ausgewählte Teil (Klick im Viewport oder in
  der Hierarchie). Der erste Klick wählt das ganze Teil (die Wurzel ist so groß wie es),
  der zweite den Körper. Der Inspector zeigt Variante und Parameter auf Wurzel und Körpern,
  mit Knöpfen zum Öffnen des Fensters und zum Einrahmen; ein neues Teil wird eingerahmt.
- **Skizzen** mit Constraint-Solver (minimale Bewegung, Freiheitsgrade gezählt, freie
  Punkte blau): Linie, Rechteck, Mittelpunkt-Rechteck, Kreis, Bogen, Punkt, Verrundung,
  Bemaßung; Horizontal/Vertikal werden beim Zeichnen erkannt, Punkte rasten ein.
  Widersprüchliche oder überflüssige Constraints werden abgelehnt. `Wall = 2.4` in eine
  Bemaßung getippt legt den Parameter an. Unter der Skizze der Schnitt des Teils in ihrer Ebene.
- **Besser als das Original:** Körper sind Distanzfelder (`CadSdf.hpp`) – Schnitt, Schale,
  Verrundung zwischen Features können nicht „nicht berechnet werden“; ein fehlerhaftes
  Feature steht rot in der Timeline, der Rest baut weiter. Flächen heißen nach dem, was sie
  erzeugt hat (kein Topological-Naming-Problem): eine Skizze auf einer Fläche bleibt darauf,
  wenn das Teil wächst. Skizzen-Verrundungen behalten die scharfe Ecke als Konstruktion, die
  Bemaßungen daran gelten weiter.
- Vernetzt auf einem Worker (erst Entwurf, dann die gewählte Qualität), nur dort, wo die
  Fläche ist; Kanten werden geschärft, ebene Flächen neu trianguliert, gekrümmte auf
  0,01–0,05 mm vereinfacht – jeder Körper geschlossen und manifold (Bambu Studio). Jede
  Änderung baut das platzierte Teil an Ort und Stelle neu (ein Undo-Schritt): dieselben
  Objekte, Material/Collider/Skripte und angehängte Objekte bleiben, der Ursprung bleibt stehen. Geprüft mit `cadcheck`
  (Volumina gegen Handrechnung, Solver, Regionen, Speichern/Laden) und `cadpanelcheck`
  (das Fenster mit Maus und Tasten bedient).

## Animation und Kamera

- **Timeline**: jedes Feld im Inspector kann Keyframes bekommen.
- **Animations-Graph** (Zustandsautomat): spielt Modell-Clips, blendet zwischen ihnen
  über, kennt negatives Tempo und wird per Lua gesteuert. Ein **Fade-Editor** zeigt jeden
  Übergang auf einer Zeitleiste (beide Zustände, Übergabekurve, Loop-Punkte); Ausgang,
  Ende und Einstieg in den neuen Clip lassen sich ziehen oder tippen, die Kurve wählen
  (linear, weich, ease in/out), und außerhalb von Play spielt die Vorschau die Blende auf
  der Figur ab – auch halb oder viertel so schnell.
- **Retargeting** (Assets → Retarget animations): Bewegungen eines fremden Skeletts
  auf eine eigene Figur übertragen – Mixamo, ActorCore/Character Creator, Daz Genesis,
  Unreal, Rigify, VRM, BVH. Die Knochen werden automatisch einer Humanoid-Vorlage
  zugeordnet (Namen plus Aufbau des Skeletts), jede Zuordnung lässt sich per Liste
  ändern. Eine Vorschau zeigt Quelle (bei reinen Bewegungsdateien als Gliederpuppe)
  und Figur nebeneinander, mit Knochen, Schatten und Bild-für-Bild-Steuerung. Clips
  lassen sich zuschneiden und „auf der Stelle“ machen; neue kommen per Dateidialog,
  Drag & Drop oder Klick in einer Bewegungs-Bibliothek dazu – oder von einer anderen
  Figur kopiert: deren Animationen ankreuzen, vorher ansehen, übernehmen. Bei Figuren
  derselben Rig-Familie wandern auch die übrigen Knochen (Twist, Augen, Kiefer) nach
  Namen mit. FBX, BVH und `.blend`
  liest ein installiertes Blender im Hintergrund, das der Editor selbst findet – unter
  Windows, Linux und macOS.
  Geschrieben wird in die `.glb` der Figur; das Original bleibt als `.orig`, das
  Rezept als `.retarget` daneben. Daz-Exporte werden dabei repariert (Kleidung auf
  dem Körperskelett, Haare und Wimpern am Kopf). Geriggte USD-Dateien (Character
  Creator / iClone über Omniverse) stehen mit in der Figurenliste: ausgewählt, wird
  daneben eine eigene `.glb` daraus – nur die Figur, mit Skelett, Materialien, Clips und
  Blendshapes –, die dann die Bewegungen bekommt.
- **Kameras**: Verfolger, Cockpit, Kamera-Wechsler, Kamerapfade, Split-Screen.
- **RTS-Kamera** (Kamera-Modus *RTS*, Add-Menü *RTS camera*): die Sicht eines Strategiespiels.
  Gesteuert wird ein Punkt am Boden — WASD/Pfeile und der Bildschirmrand schieben ihn in
  Blickrichtung (Shift schneller), das Mausrad zoomt, Q/E und die mittlere Maustaste drehen und
  neigen, Home springt zurück; die Neigung folgt dem Zoom (nah flacher, fern von oben), das Auge
  folgt dem Gelände und hebt sich über Hügel. Kartengrenze als Quadrat, der Mauszeiger bleibt frei
  für das Spiel (`game.mouseRay`). Als Main Camera ist sie der Spieler: Play startet in ihr, ohne
  Läufer. Lua `game.rtsCamera`/`game.rtsFocus`, C# `Camera.Rts`/`Camera.RtsFocus`; `camcheck`
  prüft Startbild, Schwenk, Zoom, Rand, Hügel und Bildraten-Unabhängigkeit.
- **Multishot-Kamera** für Werbe- und Replay-Shots, darunter Dolly Zoom und Fly-by.
- **Regen auf Glasscheiben** (Glass-drops-Komponente): Perlen landen auf einer Scheibe,
  manche wachsen zu Tropfen und laufen herunter, der Film trocknet wieder; das Glas bricht
  das Dahinterliegende durch jeden Tropfen. Gilt für Glas-Materialien, auch auf bewegten
  Objekten (die Fenster einer fahrenden Straßenbahn).
- **Schmutz auf Glas**: Ein Glas-Material mit Textur trägt sie als Film auf der Scheibe --
  ihre Farbe beleuchtet wie jede Oberfläche (Staub fängt nachts das Lampenlicht, statt nur
  das Dahinterliegende abzudunkeln), ihr Alpha sagt, wie viel der Scheibe er bedeckt; was man
  hindurch sieht, nimmt dann den Tint des Materials als Glasfarbe (`lit.frag`, `glassFilm`).
- **Zwischensequenzen aus Lua mitten im Level**: ein Skript führt die Kamera
  (`game.setCameraPos`/`Dir`/`Fov`) und gibt sie danach mit `game.releaseCamera()` an den
  laufenden Spieler zurück, dessen Kapsel die ganze Zeit stehen blieb.
- **Sequencer** (View > Presentation > Sequencer): Kamera-Shots, Animationen und Ton auf
  einer Uhr. Shots schneiden sich selbst, eine obere Kameraspur übersteuert eine untere;
  Animationsstreifen mit Start, Tempo und Loop; Tonspuren wie in einer DAW (Wellenform,
  Trimmen, S-Kurven-Blenden, Pegel in dB, Mute/Solo, Mixer-Kanal). Abgespielt vom Player
  und von Skripten (`game.playSequence`, C# `Sequence.Play`). *Camera from view*
  (Strg+Alt+C) und *Align to view* (Strg+Alt+0) setzen Kameras dorthin, wo der Viewport
  steht.
- **Orbit mit der Maus** und `walker.lua` als Third-Person-Steuerung.

## Gameplay

- **Städtebau-Spiel** (Add-Menü *Gameplay → City game*, gespielt durch die RTS-Kamera der
  Szene): Der echte Ort einer Szene (Weltgenerator *Ein echter Ort*) wird als Stadt übernommen —
  jedes Gebäude ein Grundstück mit Bewohnern oder Arbeitsplätzen, nach Geschossfläche, Adresse
  von der Stadt. Werkzeuge: Straße ziehen (rastet an Straßen ein, Brücke über Wasser, reißt ab
  was im Weg steht, gradiert nur die Straßen in der Nähe), Zonen malen (Wohnen, Wohnen dicht,
  Gewerbe, Industrie: Grundstücke entlang der Straßen, weg von Bahn, Wasser, Hängen und
  Nachbarn), Entzonen, Abriss, Info-Karte. Nachfrage (Arbeit hier und in der Region, Läden je
  Einwohner, Steuersätze) startet Baustellen — Bauzaun, Bagger, Rohbau mit Gerüst, Kran bei
  großen — und die fertigen Häuser setzt der Stadtgenerator im Look der Stadt, in Zellen im
  Hintergrund abgeleitet. Abgerissene Altbauten übernehmen ihre 500-m-Kachel in eigene Zellen
  (gleiche Häuser, gleiche Hausnummern) und blenden die Kachel der Stadt im selben Frame aus.
  HUD: Datum, Einwohner, Kasse mit Monatssaldo, Nachfrage-Balken, Tempo (Pause/1/2/3),
  Haushalt mit Steuersätzen, Nachrichten, Zonenansicht. Spielstand pro Projekt und Szene
  (`saves/<projekt>/city-<szene>.json`), monatlich und beim Beenden; Stop gibt Szene, Straßen
  und Gelände zurück. Tasten: 1–7 Werkzeuge, I Info, Z Zonen, B Haushalt, Leertaste Pause,
  +/− Tempo, [ ] Pinsel, Entf Abriss, Esc legt das Werkzeug weg. `citygamecheck` prüft die
  Simulation (`--scene <datei>` rechnet die Startzahlen einer echten Szene), Test-Hook
  `FITZEL_CITY` spielt ohne Hände (Zonen, Straßen, Tage, Kamera, `shot=` schreibt das Bild).
- **Zwei Skriptsprachen: Lua oder C#.** Beim Anlegen eines Projekts wählbar (oder
  später in den Game Settings). C# läuft auf eingebettetem .NET 10, unter Windows und
  Linux (dort mit VS Code, VSCodium oder Rider als IDE); das Projekt
  bekommt wie bei Unity eine Visual-Studio-Solution (`Assembly-CSharp.csproj`
  über alle `.cs` in `scripts/`). Der Editor baut im Hintergrund, sobald eine
  Datei sich ändert, zeigt Fehler im Fenster „C# Scripts“ und lädt bei jedem Play
  die neue Assembly. Skripte sind `Behaviour`-Klassen mit `Start`/`Update`/
  `OnDestroy`, öffentliche Felder stehen auf der Script-Karte. Lua und C# dürfen
  auf demselben Objekt nebeneinander laufen; C# kann dabei alles, was Lua kann
  (dieselben Engine-Funktionen dahinter). Export liefert nur die übersetzte
  DLL aus. API und Grenzen: [csharp-scripting.md](csharp-scripting.md).
- **KI-Assistent über Ollama** (lokal oder im LAN, [assistant.md](assistant.md)): In
  beiden Code-Editoren schlägt ein Coder-Modell beim Tippen vor, was als Nächstes kommt
  (grau an der Schreibmarke, Tab übernimmt, Alt+# fragt sofort), Strg+I ändert die
  markierten Zeilen nach Anweisung mit Vorschau, „Fix problem with AI“ repariert den
  Fehler an der Schreibmarke. Das Fenster *View → Assets → Assistant (AI)* ist ein Chat, der den
  Editor über Werkzeuge bedient: Szene ansehen, Objekte anlegen, verschieben, färben,
  löschen, Komponenten setzen, Skripte schreiben und anhängen, Play/Stop, Log lesen —
  jede Szenen-Änderung ein Undo-Schritt, auf Wunsch erst nach „Allow“. Er kennt die
  Bedienung des Editors (Tasten, Maus, Menüs, Panels) aus [editor.md](editor.md).
- **C#-Editor eingebaut** (*Assets → C# Editor*), wie ein kleines VS Code: Tabs,
  Completion beim Tippen mit Doku zum markierten Eintrag, Signaturhilfe in
  Aufrufen, in `Entity.Find("…")` die Objektnamen der offenen Szene, Quick Info beim Hovern, Fehler und Warnungen als Wellenlinien schon
  beim Tippen (plus Problemliste), semantische Farben, F12/Strg+Klick zur
  Definition, Umschalt+F12 Referenzen, F2 Umbenennen über Dateien hinweg,
  Umschalt+Alt+F Formatieren, Strg+F Suchen, Strg+G Zeile, Strg+/ Kommentar,
  Klammern und Anführungszeichen schließen sich selbst. Dahinter steckt Roslyn
  aus dem installierten .NET-SDK (als eigener Prozess), also derselbe Compiler,
  der die Skripte baut. Visual Studio bleibt einen Menüpunkt entfernt.
- **Physik** mit Jolt, dazu Stoff und Softbodies (Vorhang, Flagge).
- **Figuren mit Kollision**: `game.moveCharacter` lässt eine Figur als Kapsel durch die
  Welt laufen – auf Straßen und Brücken statt durch sie hindurch, vor Wänden stehen
  bleibend, Bordsteine hinauf und über Kanten hinab. Auf Gelände stehen die Füße auf
  dem gezeichneten Boden. `walker.lua` nutzt das.
- **Inverse Kinematik**: Komponente „Inverse Kinematics“ stellt die Füße einer animierten
  Figur auf den Boden unter ihnen – Bordstein, Treppe, Hang –, senkt den Körper so weit
  wie der tiefere Fuß braucht und kippt einen stehenden Fuß mit der Neigung. Hände per
  `game.reach` an einen Punkt (Türgriff, Lenkrad, zweite Hand an der Waffe). Die Beine
  und Arme werden am Skelett selbst gefunden (Character Creator, Mixamo, Unreal,
  Blender, Daz).
- **Federknochen** (Komponente „Spring Bones“): Knochen, die keine Animation bewegt –
  Zopf, Haarsträhnen, Ohrringe, Bauch, Brust –, bekommen eine gedämpfte Feder und
  schwingen nach, wenn sich die Figur dreht, geht oder anhält; Frequenz, Dämpfung,
  Stärke und größter Winkel einstellbar. Der Schwingpunkt ist der nächste Knochen
  (Ketten wie Haar) oder die Mitte der Vertices, die der Knochen bewegt – nichts muss
  von Hand gesetzt werden. Geprüft mit `springcheck` (auch `--model` an einer echten Figur).
- **Angeschubste Gliedmaßen** (`game.push` / `Entity.Push`): ein Skript stößt einen Arm
  oder ein Bein an einer Stelle der Haut an (die `game.rayFigure` findet), und die Gelenke
  darüber geben nach – aus der Schulter am meisten, Ellbogen und Hand weniger, was unter
  der Stelle hängt, schlenkert nach – und federn gedämpft zur Animation zurück. Ein Stoß
  nahe am Gelenk bewegt weniger als am Ende der Gliedmaße; Stöße addieren sich, nie mehr
  als der größte Winkel. Vor den Federknochen, also schwingt mit, was an der Gliedmaße
  hängt. Geprüft mit `pushcheck`.
- **Mesh-Kollider für Modelle**: ein statisches Modell kollidiert als seine eigenen
  Dreiecke statt als Hülle – Türen, Durchbrüche und Treppen sind begehbar, Laub, Gras
  und Decals bleiben außen vor. Physik auf dem Root eines importierten Modells macht
  alle Teile darunter fest (eine ganze Halle mit einem Klick); jede Kopie eines Modells
  teilt sich ein Mesh.
- **Fahrzeuge**: ein Auto und ein Gleiter mit festem 120-Hz-Takt, Reifenspuren,
  Kondensstreifen und Gischt.
- **Ein- und Aussteigen** (`car_driver.lua`): eine Figur geht auf `F` hinter das Ende
  der Fahrertür, fasst den Griff, zieht sie auf und steigt mit einer Mocap-Animation
  ein; innen zieht sie die Tür an der Verkleidung zu, setzt die Füße in den Fußraum
  und die Hände ans Lenkrad, das sich mit einschlägt – und fährt das Auto. Wieder `F`:
  anhalten, Tür von innen aufstoßen, aussteigen, am Griff zudrücken, zu Fuß weiter.
  Was vom Körper zwischen Tür und Auto ist, drückt die Tür auf statt durch sie zu
  gehen; Schnapp- und Zuschlag-Geräusch kommen von der Tür. Ein stehendes Auto ohne
  Gas hält mit der Handbremse; der Stadtverkehr hält für Figuren zu Fuß auf der
  Fahrbahn. Neu in Lua dafür: `game.spawnVehicle`/`driveVehicle`/`leaveVehicle`/
  `drivenVehicle`, Füße in `game.reach`, `takeover` im Figuren-Controller.
- **Renn-Baukasten**: Gegner-KI, Startaufstellung, Checkpoints, Boost-Pads, HUD,
  Bestenliste, Schwierigkeitsstufen, Showroom als Startmenü.
- **Waffen**: Lock-on-Raketen für die Fahrzeuge; für Figuren eine Pistole (siehe Schießen).
- **Fertige Komponenten**: Trigger, Szenenwechsel, Mover, Spinner, Spawner, Lift, Tür,
  Sammelobjekte, Partikel.
- **Bewegte Plattformen**: Ein Mover (hin und her, mit Pause an den Enden und
  Phasenversatz) oder ein Spinner (dreht sich um eine Achse oder wippt) mit statischer
  Physics-Komponente nimmt seinen Kollider mit: Lifts, Fähren, Stempel, die vom Rand
  schieben, Drehscheiben, Kehrarme, Wippen, Drehbrücken. Was darauf steht, fährt mit;
  auch Teile darunter mit eigenem Kollider bewegen sich mit. Im Add-Menü als *Moving
  platform*, *Turntable* und *Seesaw*.
- **Gegner markieren** (Enemy-Komponente): Name und Farbe, sonst keine Funktion – der
  Editor zeigt die Bounding Box des Objekts halbtransparent in dieser Farbe, damit die
  Gegner eines Levels zwischen der Kulisse auffallen. Nur im Editor: nicht im Play,
  nicht im Player, nicht im Bake.
- **Nässe** (Wet-Komponente): Wasserfilm auf einem Modell – dunkler, glänzend, mit
  Tropfen, die über die UVs auf der Haut bleiben, auch wenn die Figur sich bewegt. Ein
  Emitter mit „Wets objects“ (die Dusche) macht ein Objekt mit „Gets wet“ nass, solange
  sein Wasser in dessen Box fällt; danach trocknet es über die eingestellte Zeit.
- **Partikel aus Filmmaterial**: Das Sprite eines Emitters kann ein Bilderbogen sein
  (Spalten × Zeilen, Bilder pro Sekunde oder einmal über die Lebensdauer, benachbarte
  Bilder überblendet) – so werden Feuer und Rauch, vor Schwarz gefilmt, zu Partikeln.
  Dazu ein zufälliges Startbild (so gewählt, dass die Folge nicht mitten im Leben
  zurückspringt), jedes zweite gespiegelt, das Seitenverhältnis des Quads, Einblenden,
  weiche Partikel (sie blenden vor der Szene dahinter aus, statt hart in Glut und Wände
  zu schneiden) und Turbulenz für Funken, die nicht geradeaus steigen. Rauch (Alpha)
  wird innerhalb eines Emitters von hinten nach vorn gezeichnet. Beispiel: die
  Feuertonne auf dem Schrottplatz von FIGHT CLUB.
- **Objekte mit Lebensdauer**: `game.spawn{…, lifetime = s}`, `game.spawnPrefab(…, s)` und
  `game.destroy(id, s)` räumen Hülsen, Funken und Trümmer selbst weg; ein Stoß direkt nach
  dem Spawn erreicht das neue Objekt (C#: `SpawnInfo.Lifetime`, `e.Destroy(seconds)`).
- **Inventar** (`inventory.lua`): Gegenstände in der Welt (Collectible mit „Inventory
  item“: Name, Icon, Kategorie, Beschreibung, Anzahl) zeigen im Radius einen Hinweis;
  auf `E` stellt sich die Figur hin, bückt sich mit einer Mocap-Animation und greift
  den Gegenstand mit der Hand. `I` öffnet ein Inventar-Fenster mit Icons, Karte und
  Knöpfen: Waffen ausrüsten (in der rechten Hand), alles wegwerfen (fliegt vor die
  Füße, auf Weg oder Brücke). Neu in Lua dafür: `game.hudImage`/`imageSize`,
  `game.worldToHud`, `game.captureInput` (ein Menü hält die Tasten, Esc schließt es
  statt Play), `game.attach`/`detach`/`bonePos`/`bones` (Dinge an Knochen hängen),
  `game.collectibles`/`collectible`, `game.groundHeight` und die Tabelle `shared`
  für Skripte, die zusammenarbeiten.
- **Schießen** (`weapon.lua`): mit der ausgerüsteten Pistole über die Schulter zielen
  (rechte Maustaste), schießen (linke), nachladen (R) mit Munition aus dem Inventar –
  Mocap-Anschlag und -Rückstoß, Mündungsfeuer, Rauch und Lichtblitz, Staub und Funken
  am Einschlag, Stoß für Physik-Körper, Fadenkreuz mit Treffer-Markierung, Magazin-
  Anzeige. Neu in Lua: `game.orbitFrame` (Schulterkamera), `game.castRay` (Physik und
  gezeichnetes Gelände), `game.emit` (Partikel-Burst auf Kommando), `game.toWorld`,
  `game.attach` mit Überblendung.
- **Lua-Scripting**: mehrere Skripte pro Objekt, bei jedem Play eine frische VM. Dazu ein
  Skript-Editor mit Autovervollständigung, ein UI-Overlay (Text, Buttons, Bilder) und
  Spielstände.
- **Beispielspiele**: SKYSTRIKE (Shoot'em-up mit Hangar und High Valley), Sokoban,
  Arkanoid, Invaders, Pinball, Dosenschießen, Rhythmicker-Port.
- **DARKNESS – moderner Doom-Klon** (Projekt `doom`, spielbare Demo auf pueski.de): E1M1 aus der Blend-Datei des Nutzers,
  per Blender-Export (Maßstab Doom → Meter, Türen als eigene Knoten, Himmel offen) und
  Szenen-Generator gebaut. Pistole und Schrotflinte als 3D-Waffen vor dem Auge, besessene
  Soldaten, Schrotflinten-Sergeants und Imps mit Feuerbällen (Sicht per Strahl, Aufwachen
  durch Schüsse, Kopftreffer), explodierende Fässer mit Kettenreaktion, Türen per `E`,
  Exit-Schalter mit Aufzug, Geheimräume, Nukage-Schaden, Automap (Tab), HUD mit
  Treffer-Richtung, Titel, Tod und Level-Statistik; Sounds aus echten Aufnahmen und eigene
  Industrial-Metal-Musik. Gegner, die man nicht sieht, werden ausgeschaltet (24 geskinnte
  Figuren kosteten sonst ~20 ms). Neu dafür in der Engine: `game.door`, *Step height* am
  PlayerStart (Doom-Stufen von 0,63 m), `game.captureInput` hält auch den Läufer an,
  `game.setLight{shadows=…}`, Lampen streuen im Volumennebel (*Lamps* im Fog-Panel:
  Lichthöfe und Kegel im Dunst) und `--bake-grid <dichte>` backt das Light-Grid von der
  Kommandozeile. Dazu *Run speed* am PlayerStart (Shift rennt), `game.getLight`, und bei mehr
  als 16 Punktlichtern zeichnet der Renderer die für die Kamera wichtigsten (weich überblendet)
  statt der ersten in Szenen-Reihenfolge; der Light-Grid-Bake hört alle.
- **Schach gegen eine Engine** (`chess.lua`): Brett und Figuren aus der Szene gelesen,
  per Klick gespielt, Engine um 1250 Elo (geschätzt); dafür neu in Lua: `game.mousePos`,
  `game.mouseRay`, `game.showCursor`, `game.clone`, `game.rest` (wartet das Spiel nur
  auf den nächsten Klick, zeichnet Play höchstens 10 Bilder pro Sekunde statt voller Rate).

- **STEELWARS** (Projekt `D:\fitzel_projects\steelwars`): ein Sci-Fi-Echtzeitstrategiespiel
  mit Roboterarmeen – Baufahrzeug baut die Basis, Harvester ernten Energicum, Raffinerie,
  Kraftwerk und Strom, 10 Einheiten (u. a. fliegender Terminator, Hypercopter als Transporter,
  Infiltrator übernimmt Gebäude und Panzer), 12 Gebäude mit Verstärkung/Erweiterung aus dem
  Forschungslabor, Radar-Minimap, Nebel des Krieges, KI-Gegner in drei Stufen. Die Simulation
  ist deterministisch und läuft im **Lockstep**: Mehrspieler über einen Relay-Server
  (`fitzelserver` oder im Spiel gehostet; der Relay ist für einen öffentlichen Linux-Server
  gehärtet: Verbindungslimit, Zeitlimit bis HELLO, Rückstau-Grenze, sauberes Beenden unter
  systemd, `--probe` zum Testen). Dafür neu in Lua: `require` für mehrere
  Skriptdateien, die Tabelle `net`, `game.setLocals` (eine Armee pro Frame in einem Aufruf),
  `game.sound` (positionierte One-Shots), `game.mouseWheel`, `game.waterAt`, `game.trees`
  und `game.clearTrees` (Wald als Hindernis, Lichtung beim Bauen).
  **Agenten als Kommandanten** (`sw/agent.lua`): Jede Seite kann ein Sprachmodell führen
  (Ollama, `qwen3:8b`), als kleiner Stab mit Befehlskette – das Oberkommando beurteilt die
  Lage und befiehlt den Unterkommandanten Wirtschaft (Bauliste, Harvester, Türme, Forschung)
  und Heer (Truppenmix, Einsatz, Ziel), die zurückmelden. Antworten kommen als JSON-Schema,
  dessen Auswahl Lua festlegt (kein Angriff ohne Fabrik und Heer, kein zweites Radar, kein
  Kraftwerk bei Stromüberschuss); ausgeführt wird mit dem Gehirn der KI, Befehle laufen
  durch die Lockstep-Session. Im Gefecht-Menü: deine Seite Mensch/Agent, Gegner KI/Agenten/
  gemischt – also Agent allein gegen die KI, Agent gegen Agent (auch zwei Modelle
  gegeneinander) oder du gegen Agenten; F2 zeigt die Gedanken der Stäbe.

- **Leute mit eigenem Kopf** (`town_agents.lua`): Figuren, die ein Sprachmodell auf
  diesem Rechner steuert (Ollama, im Skript `qwen3:8b`). Jede hat Namen, Alter, Beruf,
  Arbeitszeiten und eine Wohnung in der Stadt. Sie entscheidet selbst, wohin sie geht und
  was sie dort tut, und läuft über Gehwege und Überwege hin. Wer länger in einem Gebäude
  bleibt, geht hinein. Begegnen sich zwei, bleiben sie vielleicht stehen und reden; das
  Gespräch erscheint in Sprechblasen, und beide erinnern sich daran. `H` zeigt die Liste
  aller Leute. **Chat** (`T`): Fragen an die Stadt (ein Erzähler, der weiß, wer gerade wo
  ist) oder an eine Person (`Tab`, `@Name`) – wer nah steht, bleibt stehen und antwortet
  laut, wer weiter weg ist, wie per Handy; um einen Ort gebeten, geht sie vielleicht hin.
  **Markierungen** (`M`): farbiger Pfeil mit Nummer, Name und Entfernung über jeder
  Person, am Bildrand ein Pfeil in Richtung derer, die nicht im Bild sind. **Freie
  Kamera** (`K`): fliegen mit WASD/Leertaste/Strg, umsehen mit Pfeiltasten oder rechter
  Maustaste, `1`–`8` fliegt zu einer Person und folgt ihr, `0` zur eigenen Figur.
  **Verhalten für alle**: der Skript-Parameter `CONTEXT` oder im Chat `/alle <Text>`
  („Heute ist Stadtfest im Stadtpark“) steht in jedem Prompt; alle überlegen sofort neu,
  und dort genannte Orte stehen jedem zur Wahl.
  **Befehle an die Stadt**: im Chat `/zeit 21:30` (oder `/zeit 7`, `/zeit +2`),
  `/tempo <Spielminuten pro Sekunde>`, `/laternen an|aus|auto`, `/befehle` – oder in
  eigenen Worten an „Stadt“ („mach mal Abend“, „Laternen aus!“): der Erzähler ist auch
  die Stadtverwaltung. Die Engine folgt sofort (Sonne, Himmel, Licht, Laternen), und die
  Stadt weiß davon: Uhrzeit und Laternen stehen in jedem Prompt, die Änderung als
  Ereignis in der Erinnerung aller, und alle planen neu. Die Uhr der Stadt ist die der
  Szene (`START_HOUR = -1` übernimmt sie beim Start). Neu in Lua dafür:
  `game.timeOfDay/setTimeOfDay`, `game.dayLength/setDayLength`,
  `game.streetLamps/setStreetLamps`; nach Play ist alles wieder wie vorher.
  Ohne Ollama laufen sie zu zufälligen Zielen. Dafür neu in Lua: die Tabellen `llm`
  (Anfragen an das Modell, ohne den Frame aufzuhalten; Antworten als JSON nach Schema;
  `priority` für Wartende) und `json`, dazu `game.textInput` für eigene Eingabefelder.
  Geprüft mit `llmcheck` und `agentcheck`.
- **Mehrere Figuren desselben Modells** bewegen sich unabhängig: Die erste skinnt wie
  bisher in die Meshes des Modells, jede weitere in eine eigene Kopie (`SkinCopies`).
  Vorher übernahmen alle die Pose der zuletzt gerechneten.

## Audio

- **Grundlage**: 3D-Soundquellen, Motorsounds für Auto und Gleiter, Wetter-Sounds. Gespielt
  werden WAV, FLAC, MP3 und Ogg Vorbis (Ogg erst, seit miniaudio stb_vorbis mitbekommt;
  vorher scheiterte jede `.ogg` beim Laden).
- **Mischpult wie in einer DAW** (Fenster *Mixer*, mit der Szene gespeichert): beliebig
  viele **Channels**, jede Klangquelle hängt an genau einem – Audio Sources wählen ihren
  im Inspector, `game.sound(..., channel)` pro Aufruf, Wetter/Zonen spielen auf *Ambient*,
  Schüsse und Fahrzeuge auf *SFX*, Songs und Synths auf *Music*. **Aux-Busse** mit
  **Sends** pro Channel (Pegel, vor oder nach dem Fader), **Insert-Effekte** auf Channels,
  Bussen und Master (EQ, Filter, Kompressor, Delay, Reverb, Chorus, Drive), Pan,
  Mute/Solo (Busse sind solo-sicher) und Stereo-Meter mit echten Pegeln. Ein Kanal
  kann in einen anderen Kanal laufen statt auf den Master (**Untergruppe**; Schleifen
  werden abgelehnt). Ältere Szenen
  bekommen das Standardpult mit ihren drei alten Fadern. Bedienbar ohne präzises Ziehen:
  Klick setzt, Mausrad in Schritten, Doppelklick auf den Standard, −/+ an jedem
  Effekt-Parameter. **Global (all scenes)**: ein Pult für alle Szenen des Projekts
  (`mixer.json`), es bleibt beim Szenenwechsel stehen. Geprüft mit `mixercheck` (echter
  Testton durch Channel, Send, Bus und Master; Rundlauf des globalen Pults).
- **VST3-Plugins als Inserts** (Linux): *+ Insert › VST3 plugins* listet die Effekte in
  `~/.vst3`, `/usr/local/lib/vst3`, `/usr/lib/vst3` und `$VST3_PATH` (aus der
  `moduleinfo.json` des Bundles, ohne Plugin-Code zu laden; *Rescan* nach dem Installieren).
  Unter dem Pult jeder Parameter des Plugins als Regler, in seinen eigenen Worten und
  Einheiten; *Open editor* bzw. Doppelklick auf den Slot öffnet die Oberfläche des Plugins
  in einem eigenen Fenster (X11, unter Wayland über XWayland). Der Zustand des Plugins wird
  mit der Szene gespeichert (base64 im Pult-JSON); fehlt ein Plugin auf einem Rechner, sagt
  der Slot das, reicht das Signal durch und behält die Einstellungen. Ein schlanker Host
  direkt auf den VST3-Interfaces (MIT), ohne SDK. Geprüft mit `vst3check` (eigenes
  Test-Plugin: Scan, Parameter, Zustand, Audio-Thread, Bypass, Editor mit Run-Loop).
- **Modularer Synthesizer** mit MIDI-Player und `synth.*` in Lua.
- **Song Sequencer** (View > Assets): Musik im Editor machen wie in einer DAW.
  **Instrument-Spuren** spielen MIDI-Clips über einen fitzel-Synth-Patch (neun
  Werks-Patches oder die eigenen), ein **General-MIDI-Drumkit** oder ein
  **VST3-Instrument** (Linux; eigenes Editorfenster, Zustand im Song gespeichert, Tempo
  und Position im Process-Context); **MIDI-Spuren** spielen das Instrument einer anderen
  Spur auf eigenem Kanal; **Audio-Spuren** mit Clips aus Sounddateien (Trim, Fades,
  Gain, Wellenform). Jede Audio- und Instrumentspur kann einen **eigenen Mixer-Kanal**
  bekommen („Song: Drums“, läuft in *Music*) mit dessen Inserts (auch VST3-Effekte),
  Sends und Fader; alle Ausgänge eines Songs entstehen in einem Renderdurchgang,
  bleiben also sample-genau. Clips ziehen, mit Strg kopieren, an den Kanten kürzen, teilen,
  Inhalt loopen; **Piano Roll** mit Zeichnen, Verschieben, Länge, Quantisieren,
  Transponieren, Legato und gemalter Velocity; Spielen und **Aufnehmen** über die
  Computertastatur oder ein MIDI-Keyboard; Loop-Bereich, Metronom, Mute/Solo, Pegel,
  Pan, Meter, Undo/Redo samt Auswahl, MIDI-Import und -Export, **Bounce nach WAV**
  (auch ohne Editor: `songcheck --bounce song.json out.wav [projekt]`).
- **Video Sequencer** (View > Assets): Filme schneiden wie in einem Schnittprogramm –
  Trailer, Intro, ein Video für eine Werbetafel im Spiel. Medien-Bereich, Bild, Inspector,
  Spuren: **Videospuren** übereinander (die obere deckt), **Audiospuren** darunter; Clips
  aus Videos (mit Ton), Bildern, Sounds und den **Songs des Song Sequencers** (selbst
  gebounct), dazu **Titel** (Schrift, Kontur, Schatten, Platte, mehrzeilig) und
  **Farbflächen**. Ziehen, Alt-Kopie, auf eine andere Spur, Kanten trimmen (mit
  Einstiegspunkt), Fades an den Ecken, **Überblendung** durch Überlappen, Schneiden mit
  S, Ripple Delete, Geschwindigkeit ¼× bis 8×, Ton auf eine eigene Spur, Snap an Schnitte,
  Filmstreifen und Wellenformen auf den Clips, Undo/Redo samt Auswahl. Im Bild
  verschieben, skalieren, drehen; Bewegung von Start- zu End-Stellung (Ken Burns).
  Abspielen mit Ton, J K L, Bereich mit I/O. **Export** im Hintergrund als MP4 (H.264,
  H.265), WebM, ProRes, `.fvid` (das Video-Format des Spiels) oder WAV – derselbe
  Compositor wie die Vorschau. Videos liest und schreibt **das ffmpeg des Rechners** (nicht
  gelinkt, nicht im Spiel); ohne ffmpeg gehen Bilder, Titel, Ton, `.fvid` und WAV. Filme
  liegen in `content/films/`. Geprüft mit `videoseqcheck` (Frames, Compositing, Mix,
  Export pixel- und samplegenau gegen von ffmpeg erzeugte Testdateien) und
  `videoseqpanelcheck` (echte Maus- und Tastenereignisse).
  Noten landen sample-genau, auch mitten in einem Audioblock. Songs liegen als JSON in
  `content/songs/`; im Spiel spielt sie die Komponente **Song Player**, Skripte steuern
  sie mit `song.*` (Spuren stumm schalten, Tempo, Takt/Schlag) bzw. `Song.*` in C#.
  Geprüft mit `songcheck`, `songpanelcheck` und `songplaycheck`.
- **Musik-API** mit Songuhr, Filtern und Analyse (für Rhythmusspiele).
- **Loops aus Skripten**: `game.loop(key, sound, laut, tonhöhe [, x, y, z, …])` (C#:
  `Audio.Loop/LoopAt`) hält einen Loop unter einem eigenen Namen und stellt Pegel, Tonhöhe
  und Ort bei jedem Aufruf neu – für Rollgeräusche, Wind nach Höhe, Motorbrummen.
- **Sounds auf der Script-Karte**: ein Text-Parameter, dessen Vorgabe eine Sounddatei ist,
  bekommt im Inspector die Sound-Auswahl und *Preview* – abgespielt mit den gleichnamigen
  Zahlen (`TürSound` → `TürVolume`, `TürPitch`). So stellt man die Sounds eines Spiels an
  einer Stelle ein, ohne Code.

## Editor und Assets

- **Bereiche wie in Blender**: der Bildschirm ist ein Baum aus Bereichen, jeder mit einer
  Kopfzeile (welcher Editor, teilen, zusammenlegen, Griff zum Ziehen); Strg+Leertaste holt
  einen Bereich auf den ganzen Schirm. Bis zu vier 3D-Ansichten mit eigener Kamera.
  Layout in `imgui.ini`, „Reset layout“ stellt die alte Anordnung her (`areacheck`).
- **Panels**: Hierarchie, Inspector, Asset-Browser mit Drag & Drop in die Szene,
  Materialien, Prefabs (Stufe 1, Vorlagen) – auch als `.zip` zwischen Projekten, mit
  allem, was sie brauchen (Modelle, Materialien, Skripte, Klänge, Animationsgraphen);
  der Import zeigt vorher Datei für Datei, was er tun würde.
- **Add-Menü**: die Basisobjekte nach Kategorie (Formen, Lichter, Kameras, Gameplay,
  Physik, Audio, Effekte, Rennen, Welt) – jedes eine Entität mit der passenden Komponente,
  sinnvoll vorbelegt (Spot hoch oben und nach unten, Tür in Türgröße). Rechtsklick (ohne
  Umsehen) oder Shift+A im 3D-Viewport setzt es auf den Boden unter dem Mauszeiger,
  Rechtsklick in der Hierarchie als Wurzel, auf eine Zeile als Kind. Suchfeld mit
  Fokus, Enter nimmt den ersten Treffer; geprüft mit `addmenucheck`.
- **Asset-Browser**: Filter nach Name, Typ und Quelle; Raster, Liste oder Tabelle (nach
  jeder Spalte sortiert, mit Ordner, Quelle, Größe, Datum); Rechtsklickmenü, Doppelklick
  setzt ein Modell. **Import** per Dateidialog (Datei-Menü und Assets-Panel), mehrere
  Dateien auf einmal.
- **S.T.A.L.K.E.R.-Level** (`stalkerimport`, [stalker-import.md](stalker-import.md)): ein
  Level direkt aus den `.db`-Archiven eines installierten Spiels -- Geometrie, Texturen,
  Requisiten, Lichter und sein Leben: Stalker, Händler und Mutanten als animierte Figuren mit
  ihren Jobs (Patrouille, Lagerfeuer mit Gitarre, Wache, Revier), Anomalien, Strahlung,
  Minen, Levelübergänge in die anderen konvertierten Level und die Sounds des Spiels, gespielt
  von Lua in `scripts/stalker/`. Alle 18 Level von Shadow of Chornobyl EE in gut 30 Sekunden.
- **Materialvorschau**: das gewählte Material auf Kugel, Würfel oder Kachel, im Studiolicht.
- **Log-Fenster** (View > Inspect > Log): stdout und stderr mit Filter, Fehler und Warnungen
  farbig; das Terminal sieht weiterhin alles.
- **Import**: Unity-FBX und Videos.
- **USD** (`.usd`, `.usda`, `.usdc`, `.usdz`): ein Modell wie ein `.glb` -- ablegen,
  importieren, aus einem Skript laden. Die Stage wird komponiert (Sublayer, References,
  Payloads, die gewählten Varianten, Inherits), Meshes mit ihren GeomSubsets, Grundformen
  und PointInstancer kommen an, UsdPreviewSurface / MaterialX / OpenPBR / OmniPBR /
  Reallusions OmniRLPbr werden zu Farb-, Normal-, Leucht- und ORM-Map, eine durchsichtige
  Fläche wird Glas; Z-up und Zentimeter werden Y-up und Meter. Figuren kommen mit Skelett
  und Bewegung (UsdSkel): die SkelAnimation wird ein Clip, ihre Blendshapes (Blinzeln,
  Lächeln) Morph Targets -- Character-Creator-/iClone-Exporte spielen wie ein glTF.
  Zeitversätze und Zeitraten von Sublayern und References werden angewandt. Umgekehrt
  **File > Export Selection as USD / Export Scene as USD** (auch am Hierarchie-Eintrag):
  die Hierarchie mit Materialien und Maps als `.usdz` (alles in einer Datei, für AR Quick
  Look, Blender, Omniverse), `.usdc` oder `.usda`. Eigene Leser und Schreiber, keine
  USD-Bibliothek; `usdcheck` prüft sie, `sandbox/tools/usdoracle.py` gleicht sie in
  Blenders Python mit OpenUSD selbst ab.
- **3MF-Export** (File > Export Selection as 3MF, auch am Hierarchie-Eintrag): die Auswahl
  für den Slicer, verschweißt, in Millimetern, auf dem Druckbett, mit ihren Farben.
- **Bildeditor** (Assets > Image editor, oder Rechtsklick auf eine Textur im
  Asset-Browser): ein kleines Photoshop für die Texturen eines Projekts – auch so
  aufgebaut: Werkzeugleiste mit Icons links (jedes mit Tooltip: Name, Taste, Erklärung;
  Rechtsklick zeigt die Varianten), Optionsleiste des Werkzeugs oben, rechts Farbe /
  Farbfelder und Ebenen / Protokoll, Menüs Datei, Bearbeiten, Bild, Ebene, Auswahl, Filter,
  Ansicht – mit Photoshops Tastenkürzeln (V M L W C I B S E G O T U H Z, Strg+T, Strg+J,
  Strg+L, Strg+M, Strg+U, Alt+Rück, Strg+F, Ziffern für die Deckkraft …). Mehrere Bilder
  in Tabs; Ebenen mit Vorschaubild, Deckkraft, Mischmodi (Multiplizieren, Negativ
  multiplizieren, Ineinanderkopieren, Weiches Licht, Addieren, Differenz, Farbe …),
  „Transparente Pixel fixieren“, Umsortieren per Ziehen, Ebene durch Kopie / Ausschneiden,
  Sichtbare zusammenfügen. **Ebenenmasken** (Alles einblenden/ausblenden, Auswahl
  ein-/ausblenden, Maskenknopf unter den Ebenen): jedes Werkzeug malt auf der Maske wie auf
  einer Ebene – Pinsel, Verlauf, Filter, Umkehren, Verschieben –, Farben werden zu Grau
  (Schwarz verbirgt, Weiß zeigt); Masken-Miniatur mit Klick zum Bemalen, Shift+Klick
  ausschalten, Alt+Klick allein anzeigen, Strg+Klick als Auswahl, Strg+\ zurück zur Ebene;
  verschiebt man die ganze Ebene, wandert die Maske mit; Maske anwenden oder löschen.
  **Ebenenstile** (fx-Knopf, Doppelklick aufs Vorschaubild, Ebene > Layer style):
  Schlagschatten, Schein nach außen/innen, Schatten nach innen, Abgeflachte Kante und Relief
  (innen, außen, Relief, Kissenrelief; abgerundet oder meißeln), Farb- und
  Verlaufsüberlagerung, Kontur – live aus der Form der Ebene berechnet, also folgen sie jeder
  Pinselspur; Flächendeckkraft („Fill“) getrennt von der Deckkraft, fertige Stile
  (Aufkleber, Erhaben, Leuchten, Eingedrückt), Stil kopieren/einfügen/löschen. Werden nur
  dort neu gerechnet, wo sich die Form geändert hat (ein Pinseltupfer auf 2048² mit vier
  Effekten: ~6 ms). **Farbbereich auswählen** (Auswahl > Color range): Farben per Klick ins
  Bild oder in die Vorschau aufnehmen (Shift dazu, Alt weg, 3×3 gemittelt), Toleranz mit
  weichem Auslauf in L\*a\*b\*, oder Rottöne … Magentatöne, Lichter/Mitteltöne/Tiefen,
  Hauttöne; Vorschau als Maske oder Bild, umkehren, zur alten Auswahl addieren/abziehen.
  Werkzeuge: Verschieben (mit automatischer Ebenenwahl), Auswahl
  Rechteck/Ellipse, Lasso und Polygon-Lasso, Zauberstab, Freistellen mit Griffen,
  Pipette, Pinsel, Kopierstempel (Alt+Klick setzt die Quelle), Radierer, Verlauf
  linear/radial, Füllen, Weichzeichner/Scharfzeichner, Abwedler/Nachbelichter/Schwamm,
  Text (Systemschriften), Formen, Hand, Zoom. Frei transformieren (Strg+T): skalieren,
  drehen, spiegeln mit Griffen oder Zahlen. Auswahl addieren/abziehen/schneiden (auch
  mit Shift/Alt), Rand verschieben, erneut auswählen, Auswahl verändern (Erweitern,
  Verkleinern, Weiche Kante, Rand, Abrunden), Kontur füllen, Fläche füllen.
  Korrekturen: Gradationskurven, Tonwerte, Helligkeit/Kontrast, Belichtung, Dynamik,
  Farbton/Sättigung, Farbbalance, Fotofilter, Umkehren, Tontrennung, Schwellenwert,
  Verlaufsumsetzung, Entsättigen, Auto-Farbton, Auto-Kontrast. Filter: Gaußscher und
  Bewegungsunschärfe, Unscharf maskieren, Rauschen, Median, Mosaik, Wolken, Relief,
  Konturen finden, Vignette, Hochpass, Verschiebungseffekt – und für Spiele: „Make
  tileable“ (nahtlos kachelbar, mit Kachelvorschau) und „Normal map from height“.
  Bildgröße, Arbeitsfläche, Freistellen, Zuschneiden, Drehen, Spiegeln; Zwischenablage
  auch mit anderen Programmen (Screenshot einfügen); Datei als Ebene platzieren.
  AVIF öffnet und speichert er auch (libavif + libaom: Drehung, Spiegelung und Ausschnitt
  aus der Datei, 10/12 Bit, Alpha; gespeichert in 4:4:4, Qualität 85, Alpha nur bei Bedarf).
  **Trace to SVG** (Image-Menü) vektorisiert das Bild: Umrisse per Marching Squares
  subpixelgenau zwischen den Pixelmitten, Krümel weg, Ecken erkannt und wieder spitz gesetzt,
  dazwischen kubische Béziers (Schneider-Fit); Vorschau orange über dem Bild, Rechnen im
  Hintergrund; schreibt eine SVG mit einem Even-Odd-Pfad, „Save and extrude“ stellt daraus
  gleich ein Extruded-SVG-Objekt in die Szene.
  **Upscale (AI)** (Image-Menü) vergrößert alle Ebenen ×2/×3/×4 mit einem neuronalen
  Netz: Real-ESRGAN (x4plus, anime 6B, general v3 mit Denoise-Stärke) in eigenen
  Compute-Shadern auf GL und Vulkan, ohne PyTorch – gleiches Ergebnis wie PyTorch auf
  ~75 dB; dazu jedes ESRGAN-/Compact-Netz aus einem Ordner (.pth ohne Python gelesen,
  .safetensors) oder jedes Upscale-Modell eines ComfyUI-Servers (auch DAT/HAT). Kacheln mit
  Kontextrand (nahtlos, ≥60 dB zur Rechnung am Stück), Zeitbudget pro Frame, abbrechbar,
  ein Undo-Schritt; kachelbare Texturen bleiben kachelbar, durchsichtige Pixel werden
  vorher aufgefüllt, weiches Alpha durchs Netz, Cutout-Alpha scharf, „Keep grain“ holt die
  Körnung des Originals zurück.
  Speichern als PNG/JPG/TGA/BMP oder als PSD mit allen Ebenen, Masken und
  Flächendeckkraft (Photoshop öffnet sie, PSDs aus Photoshop öffnen sich hier mit Ebenen und
  Masken; die Ebenenstile reisen in einem eigenen Block mit, andere Programme sehen sie im
  zusammengefügten Bild) – Materialien, die das Bild benutzen,
  zeigen es sofort neu. Ohne ruhige Hand bedienbar: ein Strich schreibt absolut (noch mal
  drübermalen dunkelt nicht nach), der Pinsel hängt an einem Faden (Stabilisator), Linien
  von Klick zu Klick, Auswahl/Formen/Verläufe/Freistellen per Klick – Klick, das
  Polygon-Lasso Ecke für Ecke, jeder Wert ein Stepper, Raster zum Einrasten, jeder Schritt
  im Protokoll zurücknehmbar.
  **Bild aus einem Prompt** (Knopf „New image from prompt“ in der Menüleiste, File-Menü,
  Strg+Alt+N): ComfyUI auf diesem Rechner oder im LAN malt ein Bild aus einem Satz – in
  einen neuen Tab (nach dem Prompt benannt, ungespeichert) oder als Ebene ins offene Bild.
  Eigenes Fenster, nicht modal: Größe (Vorgaben oder Stepper, „wie das offene Bild“), 1–4
  Bilder auf einmal, Schritte, fester oder neuer Seed („Keep“ übernimmt den letzten),
  Fortschritt mit Schritt x / y und ComfyUIs Live-Vorschau, Abbrechen nimmt den Prompt aus
  der Warteschlange oder unterbricht ihn dort. Eingebaut: ComfyUIs Vorlage Z-Image Turbo;
  eigene Workflows aus ComfyUIs *File > Export (API)* – Prompt, Größe, Seed, Schritte und
  Anzahl findet es an den Knoten selbst. *Test* nennt Version und Grafikkarte des Servers
  und welche Modelldateien des Workflows ihm fehlen; ein Startbefehl (etwa
  `systemctl start comfyui`) startet einen schlafenden Server. Einstellungen in
  `comfyui.json` im Benutzerordner.
  **Save in assets** (Datei-Menü, Strg+Alt+S, mit offenem Projekt): ohne Dateidialog in die
  Ordner des Projekts – Name, Ordner (`textures/` oder einer mit Bildern des Projekts),
  PNG/JPG/TGA –, sofort unter Assets; ein vorhandener Name wird erst nach rotem *Replace*
  ersetzt. **Normal Map erzeugen** (Bild > Generate normal map): aus der Helligkeit als
  Höhe, in einen eigenen Tab `<name>_normal`, live beim Einstellen – Stärke, Glättung,
  Licht glätten (großflächige Schattierung von Fotos heraus), dunkel = hoch, Grün nach
  oben (OpenGL/glTF) oder unten (DirectX); kachelbare Bilder geben kachelbare Maps. Save in
  assets legt sie neben ihre Textur. **Material aus Ebenen** (Bild > Build material from
  layers): das letzte Wort eines Ebenennamens sagt, welche Map sie ist – Normal, Height
  (wird zur Normal Map), Roughness/Gloss, Metal, AO, Emission/Glow, Opacity, auch deutsch
  und als „brick_normal“ oder „WallRoughness“; alle anderen sichtbaren Ebenen sind die
  Farbe. Schreibt `<name>_color/_normal/_orm/_emission/_opacity.png` (Rauheit, Metall, AO
  ins ORM gepackt) und legt das Material an oder aktualisiert es; der Dialog zeigt vorher,
  welche Ebene was wird.
- **Wave-Editor** (Assets > Wave editor, Doppel- oder Rechtsklick auf einen Sound im
  Asset-Browser, oder Datei aufs Fenster ziehen): wav, ogg, mp3, flac öffnen, mehrere in
  Tabs. Wellenform je Kanal (Spitze über RMS, eingezoomt bis zu den einzelnen Samples),
  Zeitlineal, Übersicht als Scrollleiste, Mausrad-Zoom um den Mauszeiger, vertikaler
  Zoom. **Vorhören** über die Engine: ab Cursor, nur die Auswahl oder im Loop – genau so,
  wie das Spiel ihn spielt; verschobene Loop-Punkte hört man beim nächsten Durchlauf.
  Pegelanzeige mit Peak-Hold, Lautstärke, Tempo. **Loop-Punkte** als Marker (ziehen oder
  als Zahl), aus Auswahl/Cursor, auf Nulldurchgänge einrasten, „Find best end“ sucht das
  Ende, nach dem es am ähnlichsten weitergeht wie nach dem Start, „Crossfade seam“
  blendet die Naht weg, „Audition seam“ spielt den Übergang in Schleife. Gespeichert im
  smpl-Chunk der WAV – ein loopender Sound im Spiel (AudioSource, Wetter, Autos …)
  spielt dann den Anfang einmal und wiederholt nur den Loop. **Bearbeiten**: Ausschneiden,
  Kopieren, Einfügen (passt Kanäle und Abtastrate an), Löschen, Zuschneiden, Stille,
  Stille einfügen, Ein-/Ausblenden mit fünf Kurven, Gain, Normalisieren, Umkehren,
  Invertieren, DC entfernen, Stille abschneiden, Mono/Stereo, Resampling – auf beiden
  Kanälen oder einem, jeder Schritt rückgängig zu machen. **Analyse** der Auswahl: Peak,
  RMS, DC, Clipping, Spektrum. Speichern als WAV mit 16 (gedithert), 24 oder 32 Bit
  Float. Bedienbar ohne ruhige Hand: Klick setzt den Cursor, Shift+Klick das andere Ende
  der Auswahl, „Snap“ legt alles auf Nulldurchgänge; geprüft mit `wavecheck`.
- **Schaukeln** (Komponente „Swing“): Hängendes – Haken an der Kette, Lampe am Kabel,
  Schild, Sandsack – pendelt um seinen Aufhängepunkt, wenn es getroffen wird
  (`game.applyImpulse` mit Trefferpunkt; `weapon.lua` tut das), die Schwerkraft holt es
  zurück, die Dämpfung lässt es ausschwingen. Was in der Hierarchie darunter hängt,
  schwingt mit; bewegte Kollider gehen mit, damit der nächste Schuss es wieder trifft.
  An zwei Fäden schwingt es nur in einer Ebene („Swings: About its X/Z“), es kann
  ausgelenkt starten („Start angle“), und Dinge mit „Knocks others“ stoßen einander mit
  einer Kugel um ihr schwerstes Teil und geben den Schwung paarweise weiter („Bounce“:
  wie viel der Annäherungsgeschwindigkeit bleibt) – hörbar mit „Knock sound“: ein Klick
  pro Stoß, egal durch wie viele Kugeln er läuft, so laut wie er hart war, am Treffpunkt.
  Ein Newton'sches Pendel ist damit fünf
  Kugeln mit je einer Swing-Komponente, ohne Skript (Projekt `newton_cradle`).
- **Zerbrechendes Glas**: Eine getroffene Scheibe (Material mit „Glass“ oder durchsichtig,
  nicht Cutout) reißt vom Einschuss aus in Scherben – klein am Loch, groß am Rahmen –, die
  mit dem Schuss fliegen, fallen, abprallen und flach liegen bleiben (`game.shatter`;
  `weapon.lua` tut das, der Schuss geht durchs Loch weiter). Die Scheibe wird in den
  Dreiecken gefunden, nicht eingerichtet: ein Fenster aus zwanzig Scheiben in einem
  importierten Modell verliert genau die getroffene, nur diese eine Kopie des Modells.
- **Decals**: Komponente „Decal“ – der Kasten des Objekts legt das Bild seines Materials
  auf alles, was darin liegt: modellierte Objekte, importierte Modelle, Gelände (Plakat
  an der Wand, Riss im Boden, Moos, Brandfleck). Echte Geometrie, aus den Dreiecken
  darunter geschnitten – beleuchtet, beschattet, im Spiel und im Pathtracer. Auch auf
  Meshes aus dem Procedural-Fenster. Über das Add-Menü (Rechtsklick auf die Stelle,
  *Effects > Decal*) liegt es gleich auf der Fläche unter dem Zeiger, zu ihr gedreht, das
  Bild aufrecht; ausgewählt zeigt ein Pfeil, wohin es projiziert. Dazu
  `game.decal` für Einschusslöcher zur Laufzeit; `weapon.lua` setzt sie.
- **Kamera auf Textur**: ein Material zeigt live, was eine Kamera der Szene sieht
  (Monitor, Überwachungsbildschirm, Spiegel) -- Kamera, Bildgröße und "leuchtet wie
  ein Bildschirm" im Material-Panel; im Editor, im Play und im exportierten Spiel.
- **Maus fangen im Browser**: Der Web-Player holt sich den Mauszeiger (Pointer-Lock) bei jedem
  Klick oder Tastendruck, solange das Spiel ihn gefangen haben will – der Browser gibt ihn nur
  innerhalb einer Nutzeraktion her. Ego-Shooter drehen so die Sicht statt den Zeiger wandern zu
  lassen; Esc gibt ihn frei und beendet im Browser nicht mehr das Spiel.
- **Gebackene Lichter** („Baked only“ an der Light-Komponente): werden nicht live gezeichnet,
  nur ins Licht-Grid gebacken – direktes Licht an jeder Sonde (mit Sichtprüfung) und das
  Streulicht. Kosten zur Laufzeit nichts und zählen nicht gegen die 16 Live-Lichter: weiches
  Grundlicht für Räume, wie die Sektor-Helligkeit im alten Doom. Dazu: Licht-Grid-Bakes sehen
  die Lampen-Symbole des Editors nicht mehr (vorher steckte jede Lampe in ihrem eigenen Würfel
  und kam nie im Grid an), und Flächen lesen das Grid eine halbe Zelle vor sich statt auf sich
  (kein Abdunkeln durch Sonden unter dem Boden).
- **Beidseitige Materialien**: Häkchen „Double sided“ im Material-Panel (und
  `doubleSided` in `game.setMaterialProps`) – die Fläche wird von beiden Seiten gezeichnet,
  beschattet und wirft von beiden Seiten Schatten; die Rückseite ist beleuchtet wie die
  Vorderseite. Für Blätter, Gitter, Zäune, Stoff und Wände aus einer einzigen Fläche. Der
  glTF-Import übernimmt Blenders Einstellung bei Materialien mit Transparenz.
- **Leuchten nach Tageslicht, Fresnel-Rand, Schattenwurf abschaltbar**: „Glows“ im
  Material-Panel lässt die Emission immer, nur im Dunkeln (Nachtseite eines Planeten,
  Stadtlichter; auch im Schatten) oder nur im Sonnenlicht leuchten. „Rim“ sammelt Glühen
  und – bei Blend – Deckkraft an der Silhouette (Atmosphäre, Kraftfeld, Hologramm), „Rim
  soft edge“ blendet den äußersten Saum weich aus. „Casts shadows“ aus nimmt reine
  Leuchtkörper (Sonnenscheibe, Sternkuppel um die Szene) aus allen Schattenpässen.
- **Hierarchie im Gizmo**: Kinder folgen dem Elternteil beim Verschieben, Drehen und
  Skalieren -- ein importiertes Modell wächst an seiner Wurzel als Ganzes.
- **Komfort**: Undo, Autosave und eine Toolbar mit Piktogrammen.
- **Bedienung ohne ruhige Hand**: alles lässt sich auch klicken und eintippen statt
  ziehen.

## Auslieferung

- **Ein Spiel als Film** (`sandbox --play <Projekt> --film <Sekunden> --film-out film.mp4
  [--film-size 1920x1080] [--film-fps 30] [--film-supersample 2] [--film-shutter 4]`): Play
  auf einer festen Uhr — jedes Bild genau 1/fps lang, egal wie lange es zum Zeichnen
  braucht — und jedes fertige Bild samt Skript-HUD ins Video (MP4 über das ffmpeg des
  Rechners, sonst AVI). Der Himmel läuft dabei in voller Auflösung, und mit
  `--film-supersample` wird die Szene in bis zu dreifacher Auflösung gerechnet und
  verkleinert — Gittermasten und Seile krabbeln beim Schwenken nicht. `--film-shutter n`
  belichtet wie eine Filmkamera mit 180°-Verschluss: jedes Bild ist der Mittelwert aus n
  Momenten in der ersten Hälfte seiner 1/fps, was schnell durchs Bild zieht, verwischt
  entlang seines Wegs statt von Bild zu Bild zu springen (ein Schnitt zwischen zwei
  Momenten bleibt ein harter Schnitt). Anders als der Recorder (der Transformationen
  aufzeichnet und wiedergibt) hält das das Bild fest, so wie das Spiel es zeigt.
- **„Export Game“** erzeugt einen spielbaren Ordner: `player.exe`, verschlüsselten
  Content im `.fpak`, Ladebildschirm, eingebautes Icon, Start-Modus (zu Fuß, Auto,
  Gleiter, Attract-Screen) und optional einen Inno-Setup-Installer. Der Ladebildschirm kann
  pro Szene ein eigenes Bild zeigen (`game.json` → `loading.sceneBackgrounds`, Szene → Bild):
  eine Karte pro Level beim Levelwechsel. Die **Level-Reihenfolge** steht in den Game
  Settings (*Scene order*, `game.json` → `sceneOrder`); Skripte fragen sie mit
  `game.currentScene()`/`nextScene()` ab und gehen mit `game.loadNextScene()` (C#
  `Game.GetCurrentScene()`, `Game.LoadNextScene()`) weiter, ihre Szenen kommen immer mit in
  den Export. Ein Pack verliert keine
  Datei: eine unlesbare bricht den Export ab, das Archiv wird erst unter einem Zwischennamen
  geschrieben. Die Grafik-API wählt man in den Game Settings (*Graphics*: OpenGL oder
  Vulkan, `game.json` → `renderer`). Startet Vulkan auf einem Rechner nicht, nimmt das Spiel
  von selbst OpenGL. `FITZEL_RHI=opengl|vulkan` überstimmt die Wahl beim Start.
  Exportiert man ein umbenanntes Spiel (*Exe name*) in denselben Ordner, nimmt der Export
  das alte Programm samt `.desktop` und Icon heraus: ein älterer Player auf dem neuen
  `.fpak` zeichnet falsch (die Boot-`game.json` nennt dafür ihr Programm, `exe`).
- **Linux**: nativer Build mit `build-linux.sh` (Paket mit `build-deb.sh`), dedizierte GPU
  auf Hybrid-Laptops, Dateidialoge über zenity/kdialog, Wayland-Vollbild auf dem
  richtigen Schirm. Ein exportiertes Spiel bringt `<spiel>.png`, eine `.desktop`-Vorlage und
  `install-desktop-entry.sh` mit (Menüeintrag und Icon; `--remove` nimmt sie wieder heraus).
- **„Export for Web“** macht dasselbe Spiel zu einem Ordner für einen Webserver:
  `index.html`, der Browser-Player (`player.js`/`player.wasm`, WebAssembly + WebGL 2,
  gebaut mit `web\build-web.bat`) und `game.fpak`. Ein Player für alle Spiele, wie
  `player.exe`. Texturen werden auf ein einstellbares Maß verkleinert (Game Settings,
  Standard 2048), lange Sound-Schleifen der Engine auf eine Minute gekürzt; Spielstände
  bleiben im Browser (IndexedDB). Läuft auch auf Hostern ohne eigene Header: ein
  mitgelieferter Service Worker macht die Seite für Threads cross-origin-isoliert.
  Kopflos: `sandbox.exe --open <projekt> --export-web <ordner>` (ebenso `--export`).
  C#-Spiele laufen auch dort: Neben der Seite liegt dann `_framework/`, .NETs
  WebAssembly-Runtime mit `Fitzel.dll`, die neben der Engine startet (`web/fitzel-dotnet.js`
  verbindet die beiden).
  **„Test in Browser“** (File-Menü, **Web** neben Play, Strg+F5) exportiert das
  gespeicherte Projekt so und spielt es sofort im Editor, in der View **„Web browser“**
  (jeder Bereich kann sie zeigen, wie eine 3D-View): `webplayer`, die WebView des Systems
  (WebKitGTK / WebView2 / WKWebView, kein mitgebauter Browser, unter einem halben
  Megabyte) mit eingebautem Server, der die Header für Threads schickt. Unter Linux zeichnet
  sie die Seite offscreen und reicht jedes Bild über Shared Memory in die View (60 fps),
  Maus und Tasten der View gehen zurück; *Own window* (und der Inspektor) holt sie in ein
  eigenes Fenster, in dem sie unter Windows/macOS vorerst immer spielt. Wieder gedrückt
  lädt die Seite neu; die Konsole der Seite im Log, ihre Bildrate neben Play.
  `webplayer --selftest` prüft die WebView des Rechners, `webplayercheck` Server, WebView
  und den Weg in die View.
  Im Browser fehlen Bildschirmraum-Reflexionen und Kontaktschatten. Punktlicht-Schatten
  laufen (wie am Desktop) über ein Textur-Array (`cubefacecheck` hält den Lookup gegen den
  Treiber).
  Shader prüft `python web/shadercheck.py` offline als GLSL ES inklusive Sampler-Budget.
- **Absicherung**: 74 Prüfprogramme ohne Fenster, `check-all.bat`, ein ASan-Build
  und der Shot-Harness.
- **Engine-Audit (Oktober 2026)**: alle Engine-Quellen durchgesehen, 160 Befunde nach
  Schwere. Alle kritischen und hohen sind behoben, von den mittleren 35 ganz und 4
  teilweise, fast jeder Fix mit einem Regressionstest: präparierte glTF-, Pak- und
  Patch-Dateien werden abgewiesen, Physik-Handles sind sicher gegen doppeltes Entfernen,
  NaN legt keinen Synth mehr still. Bericht und Stand: [engine-audit-2026-10.md](engine-audit-2026-10.md).

## Offen oder angefangen

- Aus dem Audit, weil sie Aussehen oder Verhalten ändern: sRGB-Texturen, fester
  Physik-Zeitschritt, indizierte Modelle, ein gemeinsames Material-Mapping für assimp und
  glTF, Hall mit Raumgröße, Sortierung nach Render-Zustand, Pak mit MAC.
- Prefabs Stufe 2 (verknüpfte Instanzen, Overrides).
- GPU-Tracer: HDRI und Tiefenschärfe fehlen noch.
- Schatten: die ferne Kaskade nur jeden zweiten Frame rendern.
- Dunst und Himmel bei Nacht.
- Abhängigkeiten auf feste Versionen pinnen.
- GitHub Pages für `docs/index.html` einschalten.

## Nice to have

- Retargeting: ein Knopf „Replace…“ neben „Add it to the character“ – die angesehene
  Bewegung ersetzt eine gewählte Animation der Figur, Name und Einstellungen bleiben.
  Bisher: alten Eintrag entfernen, neue Bewegung hinzufügen, auf den alten Namen umbenennen.

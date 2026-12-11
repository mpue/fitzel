# Fitzel

Fitzel is a game engine with an editor, written in modern C++20 against OpenGL 3.3
core -- or Vulkan 1.3, behind a render hardware interface of its own (`FITZEL_RHI=vulkan`,
see [docs/rhi.md](docs/rhi.md)) -- Windows, Linux and macOS, with every dependency fetched at configure time and
nothing installed system-wide. You build a world in it (terrain, roads, buildings,
props, lights, scripts), press Play to play it, and export the result
as a standalone game that no longer contains the editor.

![A race through a generated city at sunset, running in the player](images/race-city.png)

With Fitzel you can:

- model a teapot with CSG in Strahl, then print it as a 3MF
- build a game in Lua or C#, side by side on the same object
- export it for Windows, Linux or the browser, with an installer if you like
- draw what an object does as an event graph instead of writing code
- generate a whole landscape from a region and a seed: rivers, towns, villages, farms, roads and forests
- pick a square on a map and have that real place built: its ground, streets, houses, rivers,
  woods and railways
- settle a country from wild land to a metropolis, with Autobahns that cross every road over or under
- set the sun to exactly where it stands over Frankfurt at 13:27 on 21 June
- sculpt mountains, wash them down with rain erosion and paint them with four PBR layers
- run rivers and waterfalls along splines
- sail a ship through a storm on an FFT ocean and walk around on its deck
- swim, dive, and watch the surf break on the beach
- grow trees in the tree generator, then knock them over or burn them down to stumps
- fill the countryside with herds, birds, fish, birdsong and pollen drifting through the sunlight
- turn the weather with one slider, from a clear sky to a thunderstorm
- build a town with shops, a cinema, traffic lights, house numbers and street signs lettered in DIN 1451
- let a village grow along its crooked lanes like a real one
- ride the tram through town and get off at the next stop
- fill the town with people who think for themselves (a local LLM) and chat with them
- tell the town to make it evening and watch the street lamps come on
- run a real town as a city builder -- streets, zones, building sites, a budget -- from an RTS camera
- lay roads with junctions, bridges, tunnels and loopings
- string up fences, walls, railway tracks and suspension bridges along splines
- design a staircase that follows the step rule and walk up it
- build skyscrapers, town houses and arch bridges from a procedural node graph, Houdini-style
- build a space station from that graph, with sliders and expressions
- furnish a house automatically, room by room
- make boulders with weathered, lichen-covered rock textures
- model like in Blender: extrude, bevel, loop cut, modifiers, UV unwrap along seams
- keyframe any field on the timeline and blend clips in an animation state machine
- retarget Mixamo, Daz or Character Creator animations onto your own character
- let a ponytail swing with spring bones and put the feet on the stairs with IK
- shove a character's arms and legs with the mouse and watch them swing back
- hang flags, curtains and sails in the wind
- walk up to a car, open the door, get in and drive away
- race against AI opponents with checkpoints, boost pads, a leaderboard and a showroom start screen
- generate a whole race track scene from a seed
- fly a glider and leave contrails behind
- play split-screen with up to four gamepads
- fire lock-on missiles, shoot a pistol over the shoulder and pick up an inventory
- shatter windows and leave bullet holes as decals
- shoot real holes into figures and cut limbs off with a chainsaw
- set Newton's cradle swinging without writing a script
- ride moving platforms, ferries, turntables and seesaws
- get a figure soaking wet under the shower
- splash blood or mud onto the camera lens and wipe it off again
- dissolve the world cube by cube
- play DARKNESS, a modern Doom clone, all the way down to the underground station and the ENDSTATION
- command robot armies in STEELWARS over the network, or let two LLMs fight it out
- fight stickmen in FIGHT CLUB or skate with them in GRIND CLUB
- break bricks in ARKANUM, or play Tetris, Sokoban, pinball, Invaders or a rhythm game
- play chess against an engine
- explore a human brain in CEREBRUM
- walk through S.T.A.L.K.E.R. levels with their stalkers, anomalies and sounds
- launch a heavy-lift rocket in a volumetric cloud of exhaust
- render with OpenGL or Vulkan, in up to four viewports side by side
- grade the picture with AgX or ACES, bloom, god rays, a comic-book or a tilt-shift look
- write your own material and post-processing shaders, in GLSL or as a node graph, and see every
  edit live in the Shader Editor
- light a street at night with soft lamp shadows, spots that stand in the fog as beams, and dirty
  glass that catches the lamps
- bake a light grid and put a camera's live picture on a monitor or a mirror
- render a still with the path tracer, 100,000 trees included
- make music in the Song Sequencer, with a MIDI keyboard and VST3 instruments
- patch sounds together on the modular synth
- mix the game's sound on a DAW-style mixer with VST3 effects and reverb zones
- find seamless loop points in the wave editor
- direct cutscenes in the Sequencer with camera shots, animations and sound
- shoot dolly zooms and fly-bys with the Multishot camera
- record a Play run and watch it again
- cut a trailer in the Video Sequencer and play videos on billboards in the game
- film your game frame by frame, with motion blur
- paint textures in a Photoshop-like image editor, or have ComfyUI paint them from a prompt
- enlarge a texture four times with an AI upscaler that runs on the graphics card (Real-ESRGAN, no Python)
- turn a stack of layers into a PBR material
- light a scene the same way in Blender and Fitzel, and pull edits back in from Blender
- bring in Unity FBX models and crowd packs
- open USD files (.usd, .usda, .usdc, .usdz) as models -- rigged characters with their
  animation and blend shapes too -- and export the selection or the whole scene as USD
  for Blender, Omniverse, Reality Composer and AR Quick Look
- share prefabs between projects as a zip
- write code in a built-in C# editor that works like VS Code
- ask the local AI assistant to write a script or build the scene for you
- 3D-print Gridfinity bins, cable holders, pen holders, QR codes and cards
- design your own parts the way Fusion 360 does: sketches with constraints, a feature
  timeline, every number an expression over named parameters
- print your terrain as a coloured relief
- print a spider web
- cut a winter stencil to hang in the window
- put your game on a table in a room in raum, the 3D desktop

Every feature, one by one: [docs/FEATURES.md](docs/FEATURES.md). How the editor is used,
panel by panel -- the modelling mode and the UV editor, the image editor, the Song and the
Video Sequencer, level order, export: [docs/editor.md](docs/editor.md). Custom shaders:
[docs/custom-shaders.md](docs/custom-shaders.md). (Everything under `docs/` is written in
German, the scripting references included.)

It is not tied to one kind of game. Most of the work has gone into the world itself:
streamed procedural terrain that is sculpted and eroded, rivers, forests out to the
horizon, roads laid as splines with bridges, tunnels, loops, kerbs and guard rails
*derived* from them rather than placed by hand, and districts along them whose buildings
keep out of the road. Objects are modelled in the editor itself -- extrude, bevel, loop
cut -- and animated on a timeline and a state machine. A race sim, a car, a glider, a
HUD, opponents and a leaderboard come ready-made; an object's behaviour can be drawn as a
graph of events and actions; everything else is Lua, any number of
scripts per entity, each in its own environment, on a fresh VM every time Play starts
(see [docs/lua-scripting.md](docs/lua-scripting.md)) -- or C#, on embedded .NET 10, with
the same engine functions behind it (see [docs/csharp-scripting.md](docs/csharp-scripting.md)). The examples in `sandbox/scripts/`
run from a shoot-'em-up, pinball and Arkanoid to Sokoban and a game of chess played with
the mouse -- and an inventory and a pistol for a figure walked in third person. The tools themselves stay
C++, deliberately: a broken script must never be able to take an editing session with
it.

Around the roads, a **town generator** lays whole settlements from a handful of
numbers: a street grid that becomes real roads (graded, bridged, editable afterwards),
blocks zoned from a high-rise core out to detached houses, civic buildings, pavements
on kerbs, street signs in DIN lettering, traffic lights on the German sequence and bus
stops -- and life in it: traffic that keeps its distance, stops at red and crashes when
hit hard, people walking as prefabs, street lamps that come on at dusk. Modelled
objects get a Blender-style **modifier stack** (Subdivision Surface, Decimate,
Wireframe, Array, Solidify) that stays non-destructive until it is applied.

Objects can also be **procedural**: a node graph of shapes, curves, copies and point
selections -- a small Houdini -- cooked into an ordinary mesh on every change. Figures get
what a third-person game needs: motion **retargeted** from other skeletons (Mixamo,
Character Creator, Daz, Unreal, Rigify, VRM, BVH), a capsule that collides with roads,
bridges and the triangles of static models, **inverse kinematics** that stands the feet
on steps and slopes and sends a hand to a point, and an orbit camera. A material can show
what a camera in the scene sees, live -- monitors and mirrors.

Open water is a **spectral sea**: a Tessendorf FFT ocean set by wind speed, direction and
fetch, breaking on the shore, with boats that take the helm, bodies that float on their
corners and a player who swims. The editor screen is cut into Blender-style **areas** --
split, joined, any editor in any of them, up to four 3D views side by side -- and a
**Sequencer** puts camera shots, animations and sound on one clock. A finished game
exports for Windows, for Linux with its own menu entry, or as a folder for a web server.

Two things in it are not real-time and are not meant to be. A **path tracer** renders
stills of a scene properly -- bounced light, real penumbrae, a lens that opens -- for
the picture you show somebody rather than the one you play. The same tracer **bakes
indirect light** into a grid of probes that the game then lights from, which is what
lets the inside of a tunnel be darker than an open field instead of merely as bright.

The editor has one rule that outranks convention: **nothing important may require a
steady hand.** Every value that can be dragged can also be clicked and typed, a click
that drifts a little is still a click rather than the start of a drag, panels move only
by their title bar, and the double-click window is wider and more forgiving in position
than standard. None of that is a mode -- there is nothing to switch on, no second
workflow to learn and no habit from another editor that stops working; the thresholds
around the ordinary widgets are simply set wider (`engine/src/ui/Gui.cpp`). Where a
tool could only be built around precise dragging, it gets a typed or stepped path
instead, and that constraint wins when it and convention disagree.

## Stack

Everything below is pulled in by `FetchContent` from
[cmake/Dependencies.cmake](cmake/Dependencies.cmake), which is also the file the
licence notices are generated from — so this table and what actually links cannot
drift apart for long.

| Concern              | Library |
| -------------------- | ------- |
| Windowing / input    | [GLFW](https://www.glfw.org/) |
| OpenGL loader        | [GLAD2](https://github.com/Dav1dde/glad) (gl 3.3 core, generated at configure time) |
| Vulkan backend       | [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers), [volk](https://github.com/zeux/volk) (loads the system's Vulkan at run time), [glslang](https://github.com/KhronosGroup/glslang) (GLSL to SPIR-V), [SPIRV-Reflect](https://github.com/KhronosGroup/SPIRV-Reflect), [VMA](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) |
| Math                 | [GLM](https://github.com/g-truc/glm) |
| Editor UI            | [Dear ImGui](https://github.com/ocornut/imgui) (docking) + [ImGuizmo](https://github.com/CedricGuillemet/ImGuizmo) gizmos + [ImGuiColorTextEdit](https://github.com/BalazsJako/ImGuiColorTextEdit) for the script editor |
| Images               | [stb_image](https://github.com/nothings/stb), [tinyexr](https://github.com/syoyo/tinyexr) for the EXR normal maps and HDRIs |
| Model loading        | [assimp](https://github.com/assimp/assimp), [cgltf](https://github.com/jkuhlmann/cgltf); USD is read and written by the engine itself (`engine/src/world/usd/`) |
| Audio                | [miniaudio](https://github.com/mackron/miniaudio) |
| Physics              | [Jolt](https://github.com/jrouwe/JoltPhysics) |
| Gameplay scripting   | [Lua](https://www.lua.org/); C# on the installed .NET 10 SDK (not fetched -- only needed for C# projects) |
| Scenes / settings    | [nlohmann/json](https://github.com/nlohmann/json) |

Versions live in `cmake/Dependencies.cmake` rather than here, for the same reason.
Nothing is installed system-wide, and **no dependency is copied into this repo**.

The first configure/build therefore needs a network connection, and Python 3 with
Jinja2 (which is what GLAD generates the loader with):

```sh
python -m pip install jinja2
```

## Layout

```
fitzel/
├── CMakeLists.txt          # top-level build
├── CMakePresets.json       # ready-made configure/build presets
├── cmake/Dependencies.cmake# every third-party dependency, and their versions
├── engine/                 # the engine, built as a static lib `fitzel`
│   ├── include/fitzel/     # public API (<fitzel/...>)
│   └── src/                # implementation
└── sandbox/                # editor + player
    ├── src/                # the runtime and the editor: main.cpp wires the frame,
    │                       # every tool, panel and system is a file of its own
    ├── assets/shaders/     # GLSL shaders (copied next to the binary)
    └── tools/              # offline checks (see "Offline checks" below)
```

## Build

### With presets (recommended)

```sh
cmake --preset default        # configure (Ninja, Debug)
cmake --build --preset default
./build/default/bin/sandbox   # run (sandbox.exe on Windows)
```

Other presets: `release` (Ninja, optimized), `asan` (see below) and `vs`
(Visual Studio solution).

On Linux, `./build-linux.sh` builds everything with the system's toolchain into
`build/linux/bin` -- it checks for missing tools first, takes `CC`/`CXX` for the
compiler and caps the jobs by memory as well as cores (a few translation units want
several GB each). On a hybrid laptop the editor asks for the discrete GPU itself
(`FITZEL_GPU=integrated` keeps the iGPU), and `./install-desktop-entry.sh` gives it a
menu entry and its icon.

### With AddressSanitizer

```sh
cmake --preset asan
cmake --build --preset asan     # or build-asan.bat on Windows
check-all.bat --asan
```

A tree of its own beside the release build, not a switch on it. A use-after-free
does not crash where the mistake is -- it crashes wherever the allocator next
hands the block out, which can be seconds and several user actions later, at an
address that says nothing about what was read. Instrumented, the same bug stops
at the read itself and names the allocation and the free beside it. It costs two
to three times the running time, which is why it is a second tree and not the
first one.

Only our own code is instrumented; the dependencies are not. ASan replaces the
process allocator either way, so heap errors are still caught inside them -- what
is given up is stack and container checking there, and with it most of the build
time and a pile of other people's findings. The one local cost is
`_DISABLE_STL_ANNOTATION`: MSVC's container red zones change what a translation
unit will link against, so they have to be off on both sides of that line.

The harnesses run under it unchanged, and all of them pass. Reproducing something
that only happens while clicking means running `build\asan\bin\sandbox.exe`
itself -- slower, but that is where the interactive bugs live.

### Plain CMake

```sh
cmake -S . -B build
cmake --build build
```

On Windows the bundled CMake/Ninja/compiler ship with Visual Studio — run the
commands from a *Developer PowerShell for VS* so the toolchain is on `PATH`.

### Installing

Windows: `build-release.bat`, then `build-installer.bat` (Inno Setup) for
`build\installer\Fitzel-<version>-Setup.exe`.

Debian and Ubuntu: `./build-deb.sh` builds the editor and player and packs them
into `build/deb/` -- `fitzel` (into `/opt/fitzel`, with a `fitzel` command and a
menu entry) and the free content as `fitzel-content-base` and
`fitzel-content-more`, the installer's components. `--engine-only` skips the
two content packages.

```sh
./build-deb.sh
sudo apt install ./build/deb/fitzel_*.deb ./build/deb/fitzel-content-base_*.deb
```

The package needs the glibc and libstdc++ it was built against, so build it on
the oldest release it is meant to install on.

Either way the editor writes nothing beside itself: its settings, window layout
and crash recovery go to `%APPDATA%\fitzel` or `~/.local/share/fitzel`, new
projects to `Documents\Fitzel`. A build that finds an older `editor.json` beside
its exe copies it over on the first start.

## Invariants

A handful of rules hold BETWEEN files and so live in none of them -- which
texture units are spoken for, which shader uniforms every material has to write
because the program is shared, when an undo push invalidates the pointers you
are holding. Breaking one of them is silent: nothing crashes, an effect simply
stops appearing, or appears somewhere else weeks later.
[docs/invariants.md](docs/invariants.md) collects them, each with the code it
was read out of.

## Extending the engine

The engine exposes a small, RAII-based core to build on:

- `fitzel::rhi::Device` — the render hardware interface every GPU call goes through;
  the OpenGL backend in `engine/src/rhi/gl` is the only code that touches OpenGL, the
  Vulkan one in `engine/src/rhi/vk` the only one that touches Vulkan
  ([docs/rhi.md](docs/rhi.md)).
- `fitzel::Window`  — GLFW window + its rhi device (OpenGL 4.3/3.3 core), frame loop helpers.
- `fitzel::Input`   — per-frame keyboard/mouse polling, mouse delta, cursor lock.
- `fitzel::Shader`  — compile/link GLSL, set uniforms (incl. GLM types).
- `fitzel::Mesh`    — vertex/index buffers with interleaved `Vertex` data; `Mesh::cube()`.
- `fitzel::Texture` — 2D textures from file (stb), raw pixels, or a checkerboard.
- `fitzel::Camera`  — first-person fly camera producing view/projection matrices.
- `fitzel::Material` — a `Shader` plus named uniform/texture parameters (`apply()`).
- `fitzel::Renderer` — forward renderer driving cascaded shadows + a lit pass over
  submitted `(mesh, material, model)` tuples, with per-pass frustum culling.
- `fitzel::CascadedShadowMap` — frustum-split directional shadows in a depth array.
- `fitzel::ShadowMap` — single-cascade depth framebuffer (simpler alternative to CSM).
- `fitzel::RenderTarget` — off-screen color+depth framebuffer for render-to-texture passes.
- `fitzel::Terrain` — `TerrainStreamer` streams an infinite, seamless fBm terrain
  as `TerrainChunk`s around the camera; `terrainHeight()` queries the field.
- `fitzel::Gui`     — Dear ImGui context + GLFW backend and the device's renderer; call
  ImGui:: directly (`fitzel::imTexture(handle)` for images).
- `fitzel::Audio` / `fitzel::Sound` — miniaudio-backed playback: looping ambient
  layers (volume-controlled) and one-shot effects, used to drive weather audio.

`sandbox/` is what ties it together, and it builds twice from mostly the same sources:
`sandbox.exe` is the editor, `player.exe` is the same world without any of the tooling
— which is the copy "Export Game" ships. What the two share is the *runtime*
(terrain, roads, vehicles, scripts, audio, the whole render path); what only the editor
has is the panels, the gizmos and the undo stack.

The scene both of them draw is an **infinite, streamed procedural landscape** under a
**day/night sky with volumetric clouds**, lit by a directional sun with **cascaded
shadow mapping** (PCF), **atmospheric fog** (aerial perspective), **raymarched
volumetric fog** in placed volumes, and a **spectral sea** (below) flooding the
valleys. The renderer exposes both a one-call path
(`begin()` → `submit()` → `end()`) and multi-pass building blocks
(`prepareShadows()` + `renderScene(view, proj, eye, clipPlane)`), which is what the
reflection and refraction passes are built out of.

Editor camera: WASD + Q/E to move, hold right mouse to look. The wheel dollies in and
out -- a notch is a fraction of the distance to whatever the view is aimed at, so it is
a stride across a valley and a nudge at a kerb, and `Ctrl`+wheel changes the field of
view instead. `F` frames the selected object; `Shift+F` toggles walking through the
scene in first person.

The toolbar under the menu bar starts with **Save** (so does `Ctrl+S`; neither saves
during Play, when the scene is the game's), then what a click does, the shapes, the
gizmo and the shading modes -- and one button for each of the main tool windows:
terrain sculpt and paint, rivers, water, roads, vegetation, splines, towns, sky,
weather, environment, materials, prefabs, assets and modelling. A button is lit while
its window is open.

**Prefabs travel between projects** as one `.zip`: *Prefabs > Export...* packs the prefab
with everything it needs -- models (with their `.meta`, so GUIDs hold), materials and
their textures, scripts and what they name, sounds, sprites, synth patches and MIDI, the
prefabs it spawns by name and the animation graphs its objects run. *Import...* shows
file by file what it would do before writing anything: an asset the project has is left
alone, a material it has under another GUID (every project's "Default") is used instead of
a copy, a file whose name is taken by a different one comes in renamed with the prefab
pointed at it, and only an older version of the same prefab is replaced (kept as `.bak`).
The engine's own content, scenes and Timeline clips stay behind, and the export says so.
A prefab also carries its animation graphs *within* a project now: dropped into a scene
whose "Graph 1" is some other machine, it brings its own under a new name.

![The editor: hierarchy, inspector, asset browser and the frame-time panel](images/editor.png)

### Rendering notes

- **Colour management & post**: the scene renders linear into an HDR (RGBA16F)
  buffer; a composite pass adds **bloom**, **god rays** (radial march from the sun's
  screen position) and an analytic **lens flare**, then applies **ACES filmic
  tonemapping** + exposure + gamma. Authored sRGB colours are linearised on use and
  the sun is an HDR radiance, so highlights bloom and the sun reads as a sun.
- **Terrain texturing**: four PBR sets (sand / rocky ground / cliff / snow) are
  **triplanar-mapped** (projected on the three world axes, blended by the normal) so
  steep faces don't stretch, and blended by height + slope. Each contributes an albedo
  *and a normal map* (triplanar Whiteout blend) for surface relief. EXR images load via
  **tinyexr**. Beyond the automatic blend, a **paint brush** hand-paints any of the
  first four layers onto the ground — stored as per-vertex weights baked into the
  terrain mesh, overriding the height/slope rule only where painted.
- **Water**: planar reflection/refraction at a fraction of the view, Fresnel from the
  index of refraction, Beer-Lambert absorption, glossy reflection from the reflection's
  mips and a GGX sun path that the bloom picks up -- on the FFT sea described under
  *Open water*. The refraction pass keeps a depth texture, so the water knows its column
  thickness: thin water at the shore gets **foam**, and submerged terrain is darkened as
  **wet** in `lit.frag`.
- **Ambient light, in three tiers**, most specific first. A **baked probe grid**
  (below) when the scene has one: sampled by world position, so it knows that under a
  bridge is not an open field. An **HDRI irradiance convolution** when an environment map
  is loaded: the right colour from every direction, but the same everywhere in the world.
  Otherwise a single **flat ambient colour**, which is the one every surface used to get.
- **SSAO**: the HDR pass writes a depth texture; a half-res screen-space ambient
  occlusion pass reconstructs view position/normal from depth and samples a hemisphere
  kernel; the composite multiplies it into the scene to darken creases and valleys. It
  is a screen-space stand-in for occlusion the baked grid actually knows about -- it
  catches the fine creases the grid is too coarse for, and the grid catches the large
  scale it cannot see off-screen.
- **Weather**: a single `weather` value (0 clear → 1 storm), drifting automatically or
  driven by a slider, ties together cloud coverage/density/wind/altitude, sun & ambient
  dimming, fog density, the sea state, lightning flashes, and rain.
- **Haze that follows the sky**: the height fog and the far terrain's aerial perspective
  fade into the colour of the sky behind them. Under a closed deck -- the cumulus
  coverage or a stratus layer -- that is a muted grey rather than the clear-sky
  gradient, with no sun glow through it, so ranges in the rain are dark instead of
  daylight-bright cut-outs against a dark sky. The weather presets carry sight distances
  that fit their weather: a clear day sees for kilometres.
- **Rain**: a box of falling line streaks that follows the camera, wind-slanted and
  depth-tested against the scene. On water it shows from any distance: drop rings with a
  small crown close up, short-lived dimples beyond, and far off a matt, blurred mirror
  with drifting shower bands (`rainwater.glsl`).
- **Post processing** lives in one panel -- exposure and tonemap, colour, bloom and sun,
  ambient occlusion, depth of field, lens, motion blur, anti-aliasing, a **comic
  look** (ink lines from the depth, cel bands, a dot screen in the dark) and a
  **tilt-shift** miniature look (a sharp band, the rest blurred, toy colours) -- every
  section with its own switch, saved with the scene. The player's graphics settings (F9) apply in
  Play only; the editor shows the scene as it was authored. Under *Custom effects* the scene
  keeps a stack of the project's own post shaders (see *Custom shaders* below), and scripts
  drive all of it in Play: `game.setTiltShift`, `game.postShader(name, {...})`.
- **Sky light and sun shadows**: the live sky is captured into a small cube (with the
  ground under its horizon) and convolved, so the shade is lit sky-blue from above, by the
  ground's bounce from below and by the sky along every rim -- as bright as the sky really
  is. The sun's cascades are read through shadow samplers, sixteen filtered taps in a
  tent, for a smooth penumbra rather than a dither for the TAA to blur.
- **Many lamps**: past 16 point lights the renderer draws the ones that matter for the
  camera, faded in and out. Eight cast shadows from a cache -- what stands still a lamp
  draws once, and each frame adds only what moved. Their shadows are **soft as under a
  real bulb**: a few looks find how far away the casters are, then a disc of looks as wide
  as the penumbra -- sharp where something stands on the ground, wider with the distance.
  A **spot** with *Cast shadows* takes a slot of the same cache, drawn only where its cone
  reaches, and stands in a placed fog volume as a **beam**, cut by those shadows.
- **Glass** refracts by its index of refraction (the same number gives its reflectance,
  4 % head-on for window glass) and is tinted by its colour on the way through. A glass
  material's texture is a **film on the pane** -- dust and grime lit like any other
  surface, so a dirty window catches the lamps at night -- its alpha how much of the pane
  it covers.
- **Wet objects**: a *Wet* component makes an object take the rain as the roads do --
  drops ring on its sky-facing film and the wet film mirrors the probe -- so a yard or a
  car park built of objects matches the street beside it.
- **Particles** can come from filmed footage: a sprite sheet played at its frame rate or
  once over a particle's life, frames blended, a random start frame, soft particles that
  fade before the scene behind them instead of cutting into it, and turbulence.
- **Camera-relative**: every vertex shader, the motion vectors and the TAA work relative to
  the eye (`camrel.glsl`), so fifteen kilometres from the origin the picture does not
  shake, smear or glitter.
- **Occlusion culling** with no bake and no occluders: each view keeps a small copy of its
  own last depth, moved to where the camera looks now, and a box behind it is not drawn --
  from a street, most of the town. What moves is carved out of the copy so it hides nothing.
- **Weather audio**: looping rain / wind / breeze layers whose volumes cross-fade with
  the weather value, plus a thunder one-shot fired on each lightning flash (via
  `fitzel::Audio`/miniaudio). Placeholder WAVs are git-ignored; generate them with the
  snippet below or drop in your own.

![A rock face under cirrus, the terrain's layers blended by height and slope](images/landscape.png)

Everything in that shot comes out of the list above: the ground is four triplanar sets
picked by height and slope with their normal maps on, the sky is the cloud shader's
cirrus layer, the haze over the far ridges is the aerial perspective in `lit.frag`, and
the sun is an HDR radiance rather than a white circle -- which is why it blooms instead
of clipping.

### Custom shaders

A project can bring its own shaders, in two places. A **material shader** decides what a
surface *is* -- base colour, normal, roughness, metalness, occlusion, emission and
opacity, pixel by pixel -- in a `surface()` function that is compiled into `lit.frag`
itself, so the sun and its cascades, the lamps and their shadows, the sky light, the
reflections, fog, rain and wounds all still happen to it. A **post shader** works on the
whole picture in an `effect()` function: on the linear HDR image before the tonemap
(haze, heat shimmer, a cast the tonemap should still round off) or on the finished one
after it (grading, a vignette, pixel art, ink outlines).

```glsl
uniform vec3  uTint;   // @color @default(1, 0.5, 0.2) @label(Glow colour)
uniform float uSpeed;  // @range(0, 5) @default(1)
uniform sampler2D uMask;

void surface(inout Surface s) {
    float m = texture(uMask, s.uv + vec2(s.time * uSpeed, 0.0)).r;
    s.albedo   = mix(s.albedo, fz_srgbToLinear(uTint), m);
    s.emission = fz_srgbToLinear(uTint) * m * 4.0;
}
```

Every `uniform` is a parameter, and the comment behind it says how it is shown
(`@color`, `@range`, `@default`, `@label`); each material wearing the shader, and each
entry of a scene's post stack, sets its own values. A small library comes with it --
hash, noise, fbm, cells, colour conversions, triplanar mapping, normal maps without
stored tangents, Fresnel, and for post the scene's colour, depth, world position and sky.

Both kinds are written as GLSL or built as a **node graph** (63 nodes, typed pins that
widen and convert the way hand-written GLSL would), and the graph is only a second way of
writing the same text: it compiles to exactly that GLSL, through the same compiler, error
list and library, and can be looked at as code or turned into code for good. Nine
finished graphs to start from and learn by -- lava, snow cover, rust, tiles, a force
field, vignette and grain, depth haze, posterize, heat shimmer -- each with a comment node
that says how it works.

The **Shader Editor** (*View > World > Shader Editor*, or *New shader* / *Edit* in the
Materials and Post panels, or a double click on a `.fshader`) has the code with
completion, a reference and live errors on one side, or the graph on a canvas wired by a
drag or by two clicks, and on the other the renderer's own preview: a material on a
sphere, cube, plane or cylinder under a sun with its cascades and a studio sky, a post
pass over a small scene with real depth. Every edit compiles into the project's library
at once, so every material wearing the shader changes in the viewport while you type;
what does not compile is marked on its line (NVIDIA's GL compiler, glslang and Mesa are
all read back to the user's own line) and the last version that did is drawn meanwhile.
An object gets a shader through a material -- the Inspector's material list offers the
project's shaders directly, and *Use on selection* gives it to everything selected.
Scripts set a material shader's values live with `setMaterialProps{shaderValues = ...}`.

Shaders are `.fshader` assets in the project; OpenGL and Vulkan get the same text, and
they run in an exported game. `customshadercheck` compiles every template and every node
of the catalogue, checks error lines, parameters and the file and graph round trips, and
draws materials and post passes on either backend; `shadergraphcanvascheck` drives the
canvas and the code editor with a simulated mouse and keyboard. Details, the full
`Surface` fields and the `fz_` library: [docs/custom-shaders.md](docs/custom-shaders.md).

### Weather sounds (not in the repo)

The weather audio loads `rain.wav`, `wind.wav`, `breeze.wav`, `thunder.wav` from a
git-ignored `sounds/` folder (path injected as `FITZEL_SOUND_DIR`). Drop in your own,
or generate procedural placeholders with Python (numpy):

```python
import numpy as np, wave
sr = 44100
def save(name, x):
    w = wave.open(f"sounds/{name}", "w"); w.setnchannels(1); w.setsampwidth(2)
    w.setframerate(sr); w.writeframes((np.clip(x,-1,1)*32767).astype(np.int16).tobytes())
rng = np.random.default_rng(7)
save("rain.wav",  rng.standard_normal(sr*5) * 0.3)               # hiss
save("wind.wav",  np.cumsum(rng.standard_normal(sr*7)) / sr * 4) # low rumble
save("breeze.wav",rng.standard_normal(sr*6) * 0.1)
t = np.arange(sr*4)/sr
save("thunder.wav", rng.standard_normal(sr*4) * np.exp(-t/1.2))  # decaying crack
```
- On laptops the app exports `NvOptimusEnablement` so it runs on the discrete GPU.

### Terrain textures (not in the repo)

The terrain textures are large and **git-ignored**. Drop these 4K sets from
[Poly Haven](https://polyhaven.com/textures) into `textures/`: `coast_sand_01`,
`aerial_rocks_01`, `rocky_terrain_02`, `snow_02` — the `*_diff_4k.jpg` (albedo) and a
`*_nor_gl_4k.png` (OpenGL normal map) for each. CMake injects the folder path at build
time (`FITZEL_TEXTURE_DIR`).

Poly Haven ships the normal maps as **DWAA-compressed EXR**, which most loaders can't
decode. Convert them to PNG once (any tool); e.g. with Python:

```python
import imageio.v2 as iio, numpy as np
for n in ["coast_sand_01","aerial_rocks_01","rocky_terrain_02","snow_02"]:
    img = np.clip(iio.imread(f"textures/{n}_nor_gl_4k.exr")[:, :, :3], 0, 1)
    iio.imwrite(f"textures/{n}_nor_gl_4k.png", (img*255+0.5).astype(np.uint8))
```

- **Cascaded shadows**: the camera frustum is split into 4 depth ranges (practical
  log/uniform blend); each cascade is fit to its sub-frustum and rendered into a
  layer of a 2048² depth `GL_TEXTURE_2D_ARRAY`. The lit pass selects a cascade by
  view-space depth and samples it with a 3×3 PCF kernel + slope/cascade-scaled bias.
- **Terrain streaming**: chunks are generated from world-space noise, so neighbours
  tile seamlessly (shared edges sample the same continuous field, incl. normals).
  Generation runs on a **worker-thread pool** (CPU `MeshData` only); the render
  thread uploads a few finished chunks per frame, so crossing chunk borders never
  stalls the frame. A generation counter discards work made stale by a rebuild.
- **Frustum culling**: each pass extracts its 6 frustum planes (Gribb-Hartmann) and
  tests every submittable's world AABB, so the reflection/refraction/main passes each
  cull against their own frustum. The ImGui panel reports visible vs culled draws.
- **Adjustable view distance**: a single control sets the streaming radius (how many
  chunk rings load) and the camera far plane together, so the cascades and clip range
  follow the visible range.
- **Terrain detail & variety**: domain warping (organic, non-grid shapes) plus
  large-scale **continent** (lowland basins / highlands), **roughness** (plains vs
  rugged mountains) and **plateau** control maps, with a rolling fBm base and a
  ridged-multifractal mountain layer raised only on rugged highlands — so different
  regions and seeds give genuinely different landscapes.
- **Terrain editor**: live ImGui tooling to shape the world. One-click landscape
  **presets** (rolling hills, alpine, canyon, mesa, archipelago, fjords) and epic-scale
  generator knobs — **valley carving**, **peak sharpness**, **relief exaggeration** —
  with a **live preview** that rebuilds on slider release. A 3D **sculpt brush** edits a
  sparse world-space height layer sampled on top of the noise: raise / lower / smooth /
  flatten / **thermal erosion** / landform **stamp** (dome, cone, mesa, crater, ridge,
  **mountain range**) / **carve** (drag a valley, Alt piles a ridge). And a **texture
  paint** brush over the automatic material blend. Sculpt edits and paint persist with
  the scene and re-drape the streamed chunks in-place without stalling the frame.
- **Terrain colour** is procedural (sand → grass → rock → snow) by world height and
  slope — steep faces turn to rock, snow only settles on flat high ground.
- **Sky & day/night**: a fullscreen pass reconstructs the world view ray per pixel
  and shades a sun-driven sky gradient. The time of day rotates the sun, which drives
  the light direction, colour (warm at the horizon) and ambient — and the whole scene
  darkens into night. The same pass also feeds the water reflection (it runs with the
  mirrored view), so clouds reflect on the water.
- **Volumetric clouds**: the sky pass raymarches a cloud slab (3D value-noise fBm
  density with a height falloff), with a secondary light-march toward the sun for
  self-shadowing and a Henyey-Greenstein phase for the silver lining.
- **Atmospheric fog**: exponential height fog + aerial perspective applied in
  `lit.frag`/`water.frag`. Distant geometry fades into a horizon haze whose colour
  tracks the time of day (and warms toward the sun via in-scatter), giving depth and
  hiding the streaming edge; valleys and water pick up ground mist.
- **Volumetric fog**: the other kind, and deliberately a separate thing from the
  bullet above. That one is a closed form -- cheap, global, and with no shape: every
  surface at the same distance gets the same amount of it, nothing can be foggier than
  its neighbour, and the sun cannot be blocked on the way in. This one is a *box* of
  participating medium, raymarched front to back against the scene depth, with its
  density taken from an animated 3D noise field and the sun sampled through the same
  cascades the surfaces use -- which buys the two things the closed form can never
  have: structure (banks, wisps, holes drifting through) and shafts. A short secondary
  march toward the sun shadows the inside of a bank against its lit rim; without it an
  evenly lit volume reads as coloured glass.

  ![Ground mist lying over the terrain at sunset](images/fog-editor.png)

  Volumes are things you *place*: a `VolumetricFogComponent` on any entity, scaled with
  the gizmo, so the box outlined when it is selected is the box that gets marched. One
  scene-wide volume in the sky settings is one more entry in the same list, for mist
  over a whole track -- it can follow the camera, because a four-kilometre box marched
  in forty steps is a step every hundred metres and the structure disappears between
  them. Volumes accumulate back to front into one buffer, so two overlapping banks read
  as one body of air rather than as whichever was drawn last. Each is drawn as its own
  proxy box rather than a fullscreen pass, which is what makes mist-per-archway
  affordable: a volume covering a tenth of the screen costs a tenth of the fill. The
  buffer runs at a fraction of the pane and is tent-filtered on the way back up.

  Two knobs are worth knowing about because they are not the obvious thing:
  **Vertical detail** squashes the noise lookup vertically. The field is addressed in
  world metres and is isotropic, so at the default scale one feature is a hundred
  metres across on *every* axis -- a forty-metre ground layer then spans two dozen
  features sideways and less than half a feature top to bottom, and reads as a flat
  pattern pulled upward. **Height falloff** raises the coverage *threshold* with height
  instead of scaling the density down. Scaling thins every column by the same curve, so
  the lid of the layer ends up an analytic surface, identical over a bank and over a
  hole; as a threshold the top is a contour of the noise -- ragged, and higher over a
  bank than over a hole.
- **Water**: planar reflection + refraction. The scene is rendered twice off-screen
  (a mirror-matrix camera with the underwater half clipped for the reflection, the
  above-water half clipped for the refraction), then the water surface blends the two
  by Fresnel, with the sea's own normals distorting the projective lookups and a
  specular sun glint. A world-space clip plane (`uClipPlane` in `lit.vert`,
  `GL_CLIP_DISTANCE0`) drives the clipping.

### Open water

The global water is a **Tessendorf FFT ocean** from a JONSWAP spectrum. What it is set by
is what a person understands: **wind speed** (Beaufort shown beside it), **direction** and
**fetch** -- how far the wind has blown over open water, which is why a pond stays calm in
a gale -- plus swell and choppiness. Three cascades (953, 117 and 15 m) are computed on a
worker thread on the CPU, deliberately: whatever floats rides exactly the surface that is
drawn, with no GPU readback, and it runs in the browser build as well. A ring mesh around
the eye reaches 20 km and reads each cascade at a mip as coarse as its own spacing, so
detail the mesh cannot carry is filtered rather than swimming; the normals per pixel carry
it instead.

![A grassy cliff over the sea in the morning, surf at its foot and a rowing boat on the swell](docs/img/sea.jpg)

- **Breakers**: a shore map (depth, distance and direction to the coast, built on a worker
  from the terrain) makes waves shoal, steepen and break at about 0.8 of the depth, run up
  the beach as a thin sheet and leave banded white water. The same model runs on the CPU
  (`Breakers.hpp`).
- **Waves that bodies make**: a damped wave equation around the eye takes wakes, rings
  and a boat's V.
- **Components**: *Buoyancy* floats a dynamic body on its corners, so it pitches and rolls;
  *Wave Maker* makes waves for figures without a body; *Boat* takes the helm on B (W/S
  throttle, A/D rudder, a propeller at the stern, a keel, a chase camera). The walking
  player swims in deep water -- Ctrl dives, Space surfaces.
- **Spray** off breakers, gale spume and mist, splashes where things land, bow spray --
  carried by the waves and lit.
- **One surface for everyone**: the car, `game.waterAt`, the underwater tint and the
  floating bodies all read the same height the shader draws.

The Water panel has presets (still pond to storm), wind with a compass, fetch, a readout
of the resulting wave height, breakers, spray, wakes and the look. Older scenes map their
old wave height to an equivalent wind. `oceancheck` measures the sea against
Pierson-Moskowitz, the shore map, the wave sim, the spray and a floated box; `watercheck`
renders the lake, a storm and a beach offscreen.

### The editor screen: areas, views, sequencer

The fixed dock layout is a tree of **areas**, as in Blender. Every area has a thin
header: a drop-down for the editor it shows, buttons to split it side by side or top and
bottom and to join it back, and a grip at its left end that cuts or joins by dragging.
`Ctrl+Space` gives an area the whole screen and back. No panel knows about any of it --
each window is docked into its area by title -- and the layout is kept in `imgui.ini`.

![The editor cut into areas: a node graph, an orthographic wireframe view, the tree generator, the Inspector, the Sequencer, the mixer desk, a 3D view and the Post processing panel](docs/img/areas.jpg)

Up to **four 3D views** run at once, each with its own camera, lens, shading mode, Post FX
and render targets, so a wireframe side view can sit beside the textured perspective.
What a frame shares -- submission, streaming, the probe, the cloud and mountain shadows
-- is still done once. The view the pointer last rested over is the active one.

The **Sequencer** (*View > Presentation > Sequencer*) lays recorded animations, camera
shots and sound files out as strips on tracks. Shots side by side cut the view by
themselves and an upper camera track overrides a lower one; animation strips have their
own start, speed and loop; audio tracks work like a DAW's -- waveforms, trims, S-curve
fades, level in dB, mute and solo, a mixer channel as output. Sequences are scene data,
played by the exported player and by scripts (`game.playSequence`). *Camera from view*
(`Ctrl+Alt+C`) puts a camera where the viewport stands; *Align to view* (`Ctrl+Alt+0`)
moves a chosen one there.

The **Song Sequencer** (*View > Assets > Song Sequencer*) is a small DAW for a game's
music. Instrument tracks play MIDI clips through one of fitzel's synth patches, a
General MIDI drum kit or a **VST3 instrument** (Linux; its own editor, its state saved
with the song); MIDI tracks play another track's instrument on a channel of their own;
audio tracks hold sound files, trimmed and faded. Clips are dragged, copied with Ctrl,
trimmed by their edges and split; a piano roll draws, moves, resizes and quantizes notes
and paints their velocity; the computer keyboard or a MIDI keyboard plays and records;
loop range, metronome, undo, MIDI files in and out and a bounce to WAV. A track can have a
channel of its own on the mixer -- its inserts (VST3 effects too), sends and fader --
going into Music, rendered in the same pass as the rest of the song. Songs are project
assets (`content/songs/`), played in the game by a **Song Player** component and steered
by scripts -- `song.mute(id, "Drums", false)` brings a layer in on the next bar.

The **Video Sequencer** (*View > Assets > Video Sequencer*) cuts films: a trailer from
the recorder's takes, an intro, a clip for a billboard in the game. Media on the left,
the picture in the middle, the picked clip's numbers on the right, tracks underneath:
video tracks stacked (the top one covers), audio tracks below, clips from videos,
pictures, sounds and the Song Sequencer's songs (bounced by themselves), plus titles
and plain colours. Clips are dragged, Alt-copied, trimmed at either end, faded by their
top corners and cut with S; two overlapping on a track dissolve into each other; a clip
is moved, sized and turned right in the picture, or animated from one look to another.
Exports run in the background to MP4 (H.264/H.265), WebM, ProRes, the game's own `.fvid`
or WAV, drawn by the same CPU compositor as the preview. Video is read and written
through **the machine's own `ffmpeg`** -- a program, not a library: nothing of it is
linked, and the exported game never needs it. Films are project files
(`content/films/`).

Beside them: a **mixer desk** (channels, aux sends, inserts -- the desk's own effects or
**VST3 plugins** with their own editors, on Linux -- meters; saved with the scene and
driving the player's mixer too), an **image editor** for a project's textures, laid out
and keyed like Photoshop (layers and blend modes, layer masks, live layer styles -- shadows,
glows, stroke, bevel, overlays --, select by colour range, lasso, free transform, curves,
retouching brushes, filters, *make tileable*, *normal map from height*, PSD files with their
layers and masks, AVIF in and out, *Upscale (AI)* with Real-ESRGAN's networks run in the
editor's own compute shaders -- tiling textures stay seamless, alpha and grain survive), a **material preview** on a sphere, cube or tile, an **Assets browser** that
filters by name, type and source and sorts a details table by any column, import from a
file dialog, and a **Log** window that shows stdout and stderr with the terminal still
seeing everything.

### Animation: a timeline, and a state machine over it

Anything the Inspector shows can be keyframed, and no field had to be registered for
that to be true. Every editor field is already declared once as a *property* -- a
label, a kind, and an accessor to the field itself -- so a track is stored as "entity 7,
component `light`, key `range`, channel 0" and resolved against the live scene when it
plays. Nothing in the animation system knows what a light or a spin is, and a component
added next month is animatable the day it gets its property table.

![The timeline, the animation graph and a script driving it](images/animation-graph.png)

The **Timeline** panel holds the scene's clips. A diamond sits in front of every
animatable field in the Inspector -- hollow, amber when the property is animated, filled
when a key sits at the playhead -- and one click records the value already dialled in.
Everything the panel does has a button as well as a gesture: the playhead moves with
transport keys and a number field, every written time snaps to the clip's grid so two
keys meant to line up actually do, and a key is selected by a click and then nudged a
frame at a time. Moving the playhead turns the preview on by itself, and an edit to an
already-animated property is *recorded* rather than fought -- which is the answer to who
owns an animated number while you are posing it.

The **Animation graph** panel is the state machine over those clips: states that each
name a clip, arrows between them, and parameters -- triggers, bools and numbers -- that
the game sets to move it along. A state can also name one of the object's *model*
animations -- the idle or walk a rigged .glb brings with it -- and then the graph poses
the skeleton itself; the picker lists the clips of the models that run the graph.
A selected transition shows its fade on a time line -- the two states as overlapping bars,
the hand-over curve, loop points -- where the exit, the end and the new clip's start can
be dragged or typed, with a fade curve (linear, smooth, ease in, ease out); outside Play
the fade plays on the figure, looped and at half or a quarter speed if asked. Conditions on an arrow are AND; "either" is a second
arrow, which is also the version you can see. `Any State` exists so "hit" or "die" does
not need an arrow out of every node. A transition cuts unless it is given a **fade**:
then the state being left keeps playing and hands its pose over for that many seconds,
mixed per joint so a swinging arm keeps its length. Only model animations fade -- a
Timeline clip's door or lamp simply switches. A state's speed may be negative -- the clip
plays backward -- and may be multiplied by a Number parameter, so the game sets the pace
as it goes: the walk at -0.5 while the figure backs away at half speed. The clip carries
on from where it is when the pace changes. Layers and blend trees are left out on
purpose, and that is written down in `sandbox/src/AnimGraph.hpp` rather than left to be
rediscovered.

An object runs one through an **Animation Graph** component; a script moves it along:

```lua
game.animTrigger(id, "open")        -- fire a trigger (it stays set until an arrow reads it)
game.animBool(id, "locked", true)
game.animNumber(id, "speed", 2.5)
game.animState(id)                  -- the state's name, for waiting on it
```

`sandbox/scripts/door.lua` is a worked example: a door that opens when you walk up to
it, with the whole scene-side setup written at the top. `sandbox/scripts/walker.lua` is
the other one: a figure walked with WASD, its graph switched between Idle and Walk. Hang a
Camera on the figure set to *Follow parent* with **Orbit with mouse**, switch the
script's `CAMERA_RELATIVE` on, and it is a third-person controller: the mouse swings the
camera round the figure, the keys walk it relative to the view and it turns to face its
way. For the simple case -- one clip,
played when the game starts -- there is an **Animator** component instead, which is
three fields and no graph.

While the game runs, the node the selected object is in lights up and its parameters can
be fired by hand from the panel. That is how you find out the graph is wrong, rather
than reading the arrows and hoping. Both halves are measured by harnesses that need no
window: `animcheck` (sampling, clamping, step interpolation, save/load) and `graphcheck`
(triggers consumed, `Any State` outranking a state's own arrow, exit time, ordering,
fades and the skeleton mixing behind them).

### Characters: retargeting, collision, inverse kinematics

A mocap library is made for a different skeleton from the figure it should move.
**Assets > Retarget animations** carries motion over from Mixamo, ActorCore/Character
Creator, Daz Genesis, Unreal, Rigify, VRM and BVH. The bones are matched to a humanoid
template by their names and the skeleton's shape, and every match can be changed from a
list; a preview stands the source (a mannequin, for a bare motion file) and the figure side
by side with bones, shadows and frame-by-frame stepping. Clips can be trimmed and made to
stay in place, come from a file dialog, a drop or a click in a motion library -- or are
copied from another figure, ticked and previewed first. FBX, BVH and `.blend` are read by
an installed Blender in the background, which the editor finds by itself -- on Windows,
Linux and macOS. The result goes
into the figure's `.glb`; the original stays beside it as `.orig`, the recipe as
`.retarget`, and Daz exports are repaired on the way (clothing on the body skeleton, hair
and lashes on the head). A rigged USD file -- a Character Creator or iClone figure
collected by Omniverse -- is in the character list too: picked, it becomes a `.glb` of
its own beside it (or in the nearest folder that may be written, Omniverse collects into
read-only ones), the figure alone with its skeleton, materials, clips and blend shapes,
which then takes the motions. Measured by `retargetcheck`.

![The Retarget animations window: the motion on a mannequin and on the figure, side by side](docs/img/retarget.jpg)

`game.moveCharacter(id, vx, vz)` walks a figure through the physics world as a capsule
(a Jolt `CharacterVirtual`): on roads and bridges rather than through them, stopping at
walls, up kerbs and down edges, the feet on the terrain as it is drawn. Static models
collide as their own triangles rather than a hull -- doorways and stairs can be walked,
foliage and decals are left out -- and Physics on the root of an import holds every part
under it.

The **Inverse Kinematics** component bends an animated figure after its clip and before
the skin: each foot is stood on the ground under it, the body lowered as far as the lower
foot needs, a standing foot tilted with the slope; ground higher than the *max step* is a
wall, not a step. `game.reach(id, "left", x, y, z [, weight])` sends a hand to a point for
the frame -- a door handle, a steering wheel, the second hand on a pistol -- and what the
hand carries follows it. The limbs are two-bone chains solved in the skeleton's own space,
the knee bending the way the animation bends it; they are found by structure (the foot or
hand, then its parents, twist bones stepped over), so Character Creator, Mixamo, Unreal,
Blender and Daz rigs need no setup. `ikcheck` measures it on a made-up skeleton in five
rigs' naming; `ikcheck --model a.glb ...` shows which joints a real figure's limbs were
found on.

`sandbox/scripts/inventory.lua` and `weapon.lua` sit on such a figure next to its
controller: things are picked up with a mocap move (straight into the bag when they lie on
a table), an inventory of icons equips and throws away, and the pistol is aimed over the
shoulder, fired and reloaded from the bag.

### USD in and out

A `.usd`, `.usda`, `.usdc` or `.usdz` is a model like a `.glb`: drop it on the editor,
import it, name it in a script. It is opened as a composed stage -- sublayers stacked,
references and payloads followed, the selected variants applied, classes inherited --
and its meshes come in the way glTF's do: transforms baked, the stage's up axis and
units turned into Y up and metres (a file that does not say is in centimetres, as USD
has it), each material's UsdPreviewSurface (or MaterialX standard surface, OpenPBR,
Omniverse's OmniPBR, Reallusion's OmniRLPbr) read into colour, normal, emission and the
packed occlusion-roughness-metalness map, a mesh's GeomSubsets each with its own material.
Cubes, spheres, cylinders, cones, capsules and planes are tessellated, point instancers
spread their prototypes, guides and invisible prims stay out. A layer's files go along
when a game or a prefab package is exported.

A character comes in rigged and moving (UsdSkel): the Skeleton a mesh is skinned to
becomes the model's skeleton, the SkelAnimations bound to it one clip on the stage's
clock -- named after the motion file it came in from -- and the blend shapes the clip
weights (a blink, a smile) come along as morph targets, added before the skin as USD
has it -- and so do a skinned glTF's morph targets and their animated weights. An Animation component or an animation graph plays it like a glTF or FBX
clip. Character Creator and iClone exports (the "Collected" folders Omniverse writes)
arrive this way, their materials too. Time samples come in on the stage's clock --
the offsets of sublayers and references applied, layers of other time codes per second
rescaled -- and where a face's weights run on past the body's motion (iClone's idle
blinking), the joints set the clip's length. A skeleton without an animation stands in
its rest pose, baked into the points. Not read: in-between shapes, animated transforms
of unskinned prims, animated points.

**File > Export Selection as USD** (also on a row of the Hierarchy) and **File > Export
Scene as USD** write the other way: the hierarchy as in the scene, every object an
Xform, its surface a Mesh with normals and UVs, its materials UsdPreviewSurfaces with
their maps. **USDZ** is one file with the maps inside (AR Quick Look, Blender,
Omniverse, Reality Composer), **USDC** and **USDA** keep the maps in a folder beside
the layer. "Stand it on the origin" centres the export and puts its lowest point at
Y 0. `FITZEL_EXPORT_USD=<file>` (with `FITZEL_EXPORT_USD_OBJECT=<name>`,
`FITZEL_EXPORT_USD_ORIGIN=1`) writes one once a scene has loaded, without the dialog.

There is no USD library behind it: the text and crate formats, the packages and the
composition are the engine's own (`engine/src/world/usd/`, `<fitzel/world/UsdLayer.hpp>`
for the layer and stage level, `<fitzel/world/Usd.hpp>` for models). OpenUSD itself is
the reference it is held against -- Blender carries its Python module, and
`blender -b --python sandbox/tools/usdoracle.py -- summary|make|check|convert|pose ...`
writes test files with it, composes them, runs its validators on what Fitzel exported,
imports that into Blender, and poses skinned meshes with UsdSkel at given times so
`usdcheck --pose` can be held against it.

### Blender beside Fitzel

`tools/blender/fitzel_exporter` is a Blender extension (4.2 and newer) that writes the
open Blender scene into a Fitzel project, plays it or opens it in the editor -- which
reloads a scene rewritten from outside by itself, and asks first if there is unsaved work
in it -- and brings the lighting changed in Fitzel back into Blender: lamps moved,
recoloured, dimmed, made or deleted, the sun and the time of day, the exposure and the
view transform. A *Live Link* does both on every save. The two light alike because the
engine has what Blender has: a physical inverse-square lamp fall-off, AgX as Blender does
it, and HDRIs at the brightness their file says. Install and use:
[tools/blender/README.md](tools/blender/README.md).

### Monitors and mirrors

A material's base colour can come from a camera instead of a texture or a video
(*Materials > Camera*): whatever wears the material shows what that camera sees, live, in
the editor, in Play and in the exported game -- at the picture size the material asks
for, glowing like a screen if it should. Each camera is drawn once per size, at most 30
times a second, into a target of its own and then copied into the texture the materials
sample, so a screen that sees itself shows the frame before instead of reading the picture
it is being drawn into. A file keeps the camera's name, never a texture.
`sandbox/src/CameraTexture.hpp`; measured by `camtexcheck` against a real GL context.

### Decals

A poster on a wall, a crack in the floor, moss on a rock, a scorch mark: give any object
a **Decal** component (*Add Component > Decal*) and a Material, and its box becomes the
decal. Whatever lies in the box -- modelled objects, plain primitives, imported static
models, the terrain -- gets the material's image laid on it, projected down the box's own
-Y; move, turn and scale the box like any object, and the box itself is never drawn. A
material with *Cutout* or *Blend* alpha is what a decal wants. Meshes the Procedural window
cooked receive like any modelled object.

The quickest way to put one down is the Add menu: right-click the spot on a wall, a mug,
a floor and pick *Effects > Decal* -- it is laid on the face under the pointer, turned so
it projects into it with the image upright, the box straddling the surface. Selected, a
decal shows an arrow down its -Y, which way it lays its image, and a tick on its top face
for the image's top: a box merely set beside a wall, unturned, still looks at the floor
and leaves the wall bare. (`FITZEL_ADDMENU=<x>,<y>|<filter>` right-clicks the 3D view at
that fraction of it and adds the first match, for a screenshot.)

The decal is real geometry, cut from the receivers' own triangles: every triangle in the
box that faces the projection is clipped to the box (a surface tilted further than
*Max angle* stays bare), lifted a centimetre and given the UV of where it lies in the
box. So it is lit, shadowed and wet like the surface under it, exact on a curved or
creased one, needs no depth prepass in this forward renderer -- and the game, the exported
player and the path tracer all draw it without knowing it is a decal. It is cut again
when the box or anything in it moves; a dynamic physics body never receives one.

Scripts throw decals too: `game.decal(x, y, z, nx, ny, nz [, size, material, spin])`
puts one where a ray hit -- by default the engine's own bullet hole -- keeping the last
256 until Play stops. `weapon.lua` leaves a hole wherever a shot lands.
`sandbox/src/Decals.hpp`; measured by `decalcheck`, and `viewcheck` draws them.

### Things that swing, glass that breaks, trees that fall

A **Swing** component turns whatever hangs -- a hook on a chain, a lamp on its cable, a
sign -- into one rigid pendulum about its pivot: struck by `game.applyImpulse` (with the
point it was hit), it swings, twists on its cable when hit off-centre and settles; what
hangs below it in the hierarchy swings with it. Hung on two strings it swings one way only
(*Swings: About its X / About its Z*), it can start pulled aside (*Start angle*), and
things that **knock** strike one another with a ball about their heaviest part and hand
their swing on, one pair at a time, and are heard doing it (*Knock sound*: one click per
blow, however many balls it passes through, as loud as it was hard) -- a Newton's cradle
is five spheres with a Swing each and no script (`~/Documents/Fitzel/newton_cradle`; Jolt's solver, which sees every
contact at once, shares the blow out among all the balls instead). **Glass breaks** when it is shot
(`game.shatter`): the pane is found in the triangles, cracks from the hole into shards --
crumbs at the hole, large pieces at the frame -- that fly on with the shot and lie where
they land, and the next shot goes through the hole. Thrown decals ride along with doors
and swings. **Trees fall and burn** (`game.fellTree`, `game.burnTree`): drawn by the
forest's own passes, and a clearing filters the resident tiles instead of regrowing the
forest. `swingcheck`, `shattercheck` and `treefellcheck` measure them.

### C# beside Lua

A project picks its scripting language when it is made, or later in Game Settings. C#
brings a Unity-style solution next to the scenes and runs on .NET 10 hosted in-process
(through hostfxr, on Windows and Linux); the editor builds in the background whenever a
`.cs` changes, shows errors in a window of their own and loads the fresh assembly at
every Play. The whole Lua API is reachable from C#, because it calls Lua's own functions
underneath; both languages run side by side, on one object too. *Assets > C# Editor* is a
small VS Code inside the editor, speaking Roslyn from the installed SDK: completion,
signature help, squiggles as you type, F12, references, renames across files. The
exported game ships the compiled assembly only.
[docs/csharp-scripting.md](docs/csharp-scripting.md) has the API and a Lua-to-C# table.

### An assistant on your own machine

Both script editors and a window of their own talk to a language model through
[Ollama](https://ollama.com) -- local, or on the LAN; nothing leaves the network. In the
editors, a coder model suggests what comes next when typing pauses (greyed at the caret,
Tab takes it) and Ctrl+I turns an instruction into a change shown before it is made. The
**Assistant** window (*View > Assets > Assistant (AI)*) does not just answer: through its tools
it lists and inspects the scene, makes, moves, colours and deletes objects, gives them
components, places models and prefabs, lays roads with bridges, sets the weather and the
clock, opens the right panel for what no tool does, writes scripts and hangs them on
objects, presses Play and reads the log -- every scene change an ordinary undo step. What
it says about Fitzel comes from Fitzel: the feature list and the scripting API are in its
instructions with the editor's keys and mouse at a glance, the manuals' chapters that fit
(the editor's own manual, [docs/editor.md](docs/editor.md), among them) go with every
question, and a component is explained from the comments in its own header.
[docs/assistant.md](docs/assistant.md) has the setup and the keys.

### Multishot camera

A camera that *shoots* an object rather than riding one. It cuts between the moves a
car advert or a replay is made of -- a hero three-quarter, a turntable orbit, a crane
down, a slider past, a push-in, a reveal, a **dolly zoom**, a bird's eye, a wheel-level
pass, a car-to-car track, a nose shot, a **fly-by** with the camera planted in the road,
an overtake -- around whatever it is pointed at. Right-click an object in the hierarchy,
pick **"Shoot this"**, and there is a working camera on it; **Preview** runs the
sequence in the viewport without entering Play.

![A multishot camera framing a car in the editor](images/multishot-camera.png)

It is not a camera path, and the difference is the point. A recorded path is a spline of
*world* keyframes, which is right for a fixed subject and useless for a car: drive
somewhere else and the whole path has to be authored again. Every move here is expressed
relative to the subject instead -- "three quarters front, one car length out, drifting
in" -- so it holds for any object, anywhere, at any speed. It is also why the subject is
*named* (an entity id) rather than read off the hierarchy as the follow camera's is: a
camera that films a car stands beside it, ahead of it, or waits for it at the kerb, and
as a child of that car every shot would be fighting its transform.

What keeps it from being a shuffle of angles:

- **Every distance is a multiple of the subject's bounding box**, never metres, so the
  same settings frame a go-kart and an articulated lorry. Below half a metre -- a desk
  toy, a chess piece -- the moves are shot as a scale model, shrunk about the subject,
  so a 30 cm Newton's cradle fills the frame instead of standing small in the room.
- **The shot list follows the subject's measured speed.** A fly-by needs something to
  fly by: below a crawl it is a camera watching a parked car, so it is weighted out and
  the standing moves come in; past motorway speed it is the other way round.
- **The eye stays out of the ground**, checked against the terrain every frame. The
  shots that live near the tarmac are the good ones and the ones that would otherwise
  end up inside a hill.
- **No shot twice in a row, alternating flanks, shot lengths that vary.** Two orbits
  back to back do not read as two shots, and cuts landing on an exact metronome are the
  clearest tell that a sequence was generated rather than cut.
- **A seed is a take**: the same seed replays the same run, so a sequence can be shot
  again after moving a light.

Mechanically it is one more mode of the existing Camera component
(`sandbox/src/MultiShot.hpp`), so it resolves to the same pose every other camera does --
and works unchanged as the Play camera, as a CameraSwitcher target, in a script, in
split screen and in the exported player.

### The world generator and real places

**View > World > World generator** makes a whole landscape from a region and a seed, in
the order the land itself decides things: ground and sea; where the water runs off
(rivers found by priority flood and checked to fall all the way to their mouth); where
people settle (flat, dry, near the river and never in it); how they get there (A* over
the ground with a grade limit, hairpins, bridges over every water, viaducts over gorges);
farms along the country roads; forest grown by the tree generator from the region's
species; rocks on the crags. Seven regions -- uplands near Kassel, an Alpine valley near
Innsbruck, a river plain, a coast, fjords near Bergen, a canyon, an island -- set all of it
down to the rock and the roof colour, every value stays editable, and the sun stands where
it stands over that place at the chosen date and hour. The plan is drawn in the panel
before anything is built, the build uses the existing generators (terrain, rivers, towns,
roads, houses, procedural rocks, vegetation), and the recipe is saved with the scene.

One **urbanity** slider runs from wild land through farmland and small-town country to a
city region and a metropolis, and the places settle as a hierarchy, as a real country
does: the biggest on the best site (spanning its river, at a confluence or a mouth), the
middle ones spaced round it, suburbs at the city's edge on its street grid and named for
it, villages between, farms in the rest; the roads join the big places first. **Autobahns**
are planned before the country roads, edge to edge past the biggest place, as long
straights and wide arcs on a 4 % grade line that becomes a viaduct where it stands high
over a valley -- and every road crosses one over or under, never level.

Or **a real place**: a square of a real map, 500 m to 4 km, picked on an OpenStreetMap map
in the panel. Its ground comes from the elevation model (with 24 km round it, so the
mountains on the horizon are the real ones), its rivers with their mapped width, its
woods where the map has them and its single trees by genus, its streets by class and
name. Every building is *decided* from its footprint and its neighbourhood -- size,
storeys, how densely it is built round, party walls, land use, what kind of settlement
it is in -- and becomes a house type of the house generator at its real size, a block or
a tower, a hall or a public building (church, school, town hall, station ...); hovering
over it in the plan says why. Railways lie on a formation graded into the measured
ground, cut into hills and banked over hollows, cross roads and rivers on railway
bridges, with roads dipping under them, and have platforms beside their tracks.
`worldcheck` and `geocheck` measure all of it; details in [docs/FEATURES.md](docs/FEATURES.md).

### Towns

**View > Construct > Town generator.** *New town at cursor* puts a small town on the 3D
cursor; a preset (village, small town, city, metropolis, suburb) sets its character,
and every number stays editable. **Lay streets** lays the grid as ordinary roads --
graded, joined in junction aprons, bridged over rivers -- and laying again replaces
exactly this town's roads and gives the old corridor back to the ground.

Everything else is *derived* from the rule and never saved: lots zoned from a high-rise
core through apartment blocks and terraces to detached houses, an industrial estate on
one side, parks, and civic buildings (town hall, church, schools, police, fire station,
hospital, station, a power plant with its line of pylons) on whole blocks -- generated,
or an imported model per kind. The derivation measures instead of trusting: a lot that
reaches into any carriageway, stands in water or is too steep stays empty, so a town
can be dropped onto a landscape that already has roads in it.

On the streets: pavements on a 12 cm kerb, level with the road; street-name signs
lettered in DIN 1451 geometry (invented German names, or the real ones of Frankfurt);
traffic lights switching on the German sequence; bus stops with shelters. The traffic
(`TrafficSim`) drives on the right with the intelligent driver model, stops at red and
calls at the stops, and near the player its cars borrow real bodies -- a hard enough
knock is a crash, and the wreck blocks the lane. Vehicle and person prefabs replace the
built-in placeholders by weight; a person prefab walks its own animation clip in step
with the pavement. A scene object with a *Traffic driver* component joins the traffic in
Play.

**Street lamps** are prefabs too (*Look > Street lamps*): the root's pivot is the lamp's
foot, and a Light component in it is its light. The town stands them on the pavement
beside the kerb, facing the street -- one side of an ordinary street, both sides of an
avenue -- clear of the traffic lights and stops. Light and glowing glass come on at
dusk. The lit shader takes sixteen point lights for the whole frame, so only the
nearest lamps light for real, faded out towards the edge of their ring; the four nearest
cast shadows when the prefab's light says so.

### City game and the RTS camera

An **RTS camera** (a camera mode, and an Add menu entry) steers a point on the ground the
way strategy games do: WASD, the arrows and the screen's edge push it, the wheel zooms,
Q/E and the middle mouse turn and lean, Home goes back; the lean follows the zoom, the eye
rises over hills, and the pointer stays free for the game (`game.mouseRay`). As the Main
Camera it is the player, and Play starts in it. Scripts steer it with
`game.rtsCamera` / `game.rtsFocus` (C#: `Camera.Rts`, `RtsFocus`).

The **city game** (*Add > Gameplay > City game*) plays a scene's real place as a town to
run, through that camera. Every building is taken over as a plot with residents or jobs by
its floor area; tools lay streets (snapping to the streets there are, bridging water,
grading only the ground near them), paint zones -- residential, dense, commercial,
industrial -- along them, dezone, demolish and show what a plot is. Demand from the jobs,
the shops per resident and the tax rates starts building sites -- a fence, a digger, a
shell in scaffolding, a crane on the big ones -- and the town generator puts up the
finished houses in the town's own look. A HUD has the date, population, money, demand,
the speed, the budget and the news; the game is saved per project and scene, and Stop
gives the scene, its roads and its ground back as they were. `citygamecheck` runs the
simulation, `FITZEL_CITY` plays it hands-free.

### Modifier stack

A modelled object -- anything made editable with Tab -- takes a **Modifiers** component
(*Add Component > Modifiers*, then *Add modifier*). The stack runs over the object's mesh
top to bottom whenever either changes, and what is drawn, collided with and walked on is
the result; editing still moves the plain mesh underneath, as Blender's cage does. Each
modifier can be switched off (kept, settings and all), moved, removed or **applied** --
baked into the mesh together with every one above it, the object squared with its new
mesh so nothing moves on screen. *Shade smooth* shares normals across faces that meet
flatter than its angle.

| Modifier | What it does |
| -------- | ------------ |
| Subdivision Surface | Catmull-Clark (or Simple), 0-5 levels; open borders follow a curve of their own. |
| Decimate | Quadric edge collapse to a share of the triangles, per material. |
| Wireframe | Every edge a solid strut of the given thickness. |
| Array | Copies in a row, shifted by the mesh's own size and/or a distance, optionally welded. |
| Solidify | Thickness along the corner normals, even at corners, the open borders walled in. |

![Modifiers on a row of objects: subdivision, decimate, wireframe, both stacked, a wire cylinder; an array and a bowl behind](docs/img/modifiers.jpg)

A new kind is one class and one line. Its settings are Property rows, which give it its
inspector fields and its keys in the scene file; `apply()` changes the mesh in place.
The geometry belongs in `sandbox/src/EditMeshModifiers.cpp`, pure and testable. A
sketch:

```cpp
// sandbox/src/Modifiers.cpp
class MirrorModifier : public modifiers::ModifierOf<MirrorModifier> {
public:
    int axis = 0;
    const char* typeId() const override { return "mirror"; }
    const char* displayName() const override { return "Mirror"; }
    const std::vector<Property>& props() const override { /* one row per setting */ }
    void apply(EditMesh& m) const override { /* change m */ }
};
// ...and in the registrar at the bottom of the same file:
add<MirrorModifier>("Mirror the mesh across one of its axes.");
```

### Procedural objects

*View > Objects > Procedural*, or a preset (Ring station, Modular station, Fuel depot):
an object described by a network of nodes instead of by its faces. Shapes (box, cylinder,
tube and cone, sphere, torus, grid), curves (circle, rectangle, a point list of your own,
resample, an SVG drawing -- its outlines, or filled with its holes), copies round a hub, in a row and onto points, sweep and revolve, extrude,
panels, lattice, thicken, subdivide, delete, and a material per set of faces. Points are
picked and filtered the Houdini way -- by box, sphere, direction, every n-th, at random --
and the pick drives copy onto points, transform and the face filters. A Prefab node places
the project's prefabs as real objects under the procedural one.

The graph is cooked into the object's ordinary mesh on every change, so the renderer,
picking, physics, prefabs, the modifier stack and export know a procedural object without
hearing of graphs, and the game never cooks. The wiring is the author's: drag from dot to
dot or click both ends; a free node with one input put down over a wire goes in between.
The canvas lays the graph out until a node is moved by hand. A curve's points have
handles in the scene -- a drag moves a point in the plane the curve lies in, the "+" on a
stretch adds one, the arrow keys move the picked point without any dragging. They stay
while a node further down is picked (a Sweep, a Revolve, the output): every curve that
reaches it moved only as a whole shows its points where they end up, through a Transform
or the first of a row of copies (`Node::carries`).

A picture becomes a solid in three steps: the image editor's *Image > Trace to SVG* finds
its outlines (marching squares between pixel centres, so an anti-aliased edge lands where
it is; corners found and put back sharp, cubic Béziers between them) and writes an SVG;
the SVG node reads it -- or any other SVG -- as curves or filled faces; Extrude makes a
closed solid of them, *Bake to mesh* a plain mesh, *Export 3MF* a print. "Save and
extrude" in the trace dialog does all of it at once (the *Extruded SVG* preset).

![A pipe swept along a curve with a torus on every picked point, and the graph that makes it](docs/img/procedural.jpg)

A node kind is a class with its settings as Property rows and a `cook()`, plus one
`add<T>` line in the registrar at the bottom of `sandbox/src/ProcNodes.cpp`; the graph,
the file format and the window know no particular kind. `proccheck` cooks and measures
every kind and the presets; `procpanelcheck` drives the window with real mouse and key
events; `FITZEL_PROC=<preset>|pick=<node>` makes a preset and opens the window on that
node, for a screenshot.

### QR codes

**View > 3D Print > QR codes**, or **QR code** in the Add menu (Shift+A, under 3D Print). Type a text --
a link, a phone number, a Wi-Fi login the panel writes for you -- pick the error
correction, the width, how thick the plate is and how far the code stands up from it,
and it is placed as a plate with the dark modules raised on it. The plate can be left
out (no background: the modules alone, for a wall that is its own background or an
inlay), and a frame of any width can run round the quiet zone in the code's colour and
height -- one grid with the modules, so even without a quiet zone it and the code are
one closed solid. The root keeps the
parameters, so "Edit selected code" re-opens a placed one and every change rebuilds it
as one undo step. The encoder is the standard's whole range (`sandbox/src/QrEncode.cpp`,
versions 1 to 40, levels L to H, digits, alphanumeric or UTF-8 bytes, the mask the
penalty rules pick); the modules are merged into closed solids, so
**File > Export Selection as 3MF** hands a slicer two watertight parts in two colours --
or, on one nozzle, a filament change at the plate's thickness. `qrcheck` reads every code
back with a reader of its own (format, Reed-Solomon syndromes, text) for all 160
version/level pairs, measures the solids, and with an out dir writes the codes as PNGs
for an outside reader (`tools/qrdecode.py`, zxing-cpp).

### Cards

**View > 3D Print > Cards**, or **Card** in the Add menu. A business card, a name badge,
a tag for a key ring, the guests' Wi-Fi card: pick a size (or type one), write the text,
choose any font the system has -- resting on one in the list shows it on the card -- and
put a QR code beside it. The card at the top of the panel is the card as it will print:
the text and the code can be dragged about on it and snap to nine anchors (the 3x3
pickers below do the same with a click, and every offset can be typed). "Shrink to fit"
makes the text smaller until it keeps clear of the code, the hole and the margin; a frame
narrows that area by its own width and a key-ring hole moves inside the frame, so
switching either on never runs one thing into another. The text and the code stand up
from the plate by a height of their own, and the panel says where the filament changes.
Letters are filled from the font's own outlines (`sandbox/src/Lettering.cpp`, curves cut
to a thousandth of the em) into closed solids -- the triangles over each glyph's corners,
walled round its outline (`PolyFill`, shared with the street signs); a glyph whose
outlines overlap, like a c with its cedilla, is built of bands drawn apart by 5 um, so the
3MF export's weld never makes an edge of four walls. `cardcheck` fills every glyph of nine
fonts (TrueType and OpenType), measures plate and relief, reads the code on the card back
and checks the text is not mirrored.

### Gridfinity

**View > 3D Print > Gridfinity**, or **Gridfinity bin** / **Gridfinity baseplate** in the
Add menu. Bins for the open Gridfinity storage system: so many 42 mm grid units across and
front to back, so many 7 mm units high, split into compartments, with a label shelf along
each compartment's back wall (its underside at 36 degrees, so it prints without support), a
scoop that rounds the front wall into the floor, the stacking lip, and holes under the feet
for 6 x 2 mm magnets and M3 screws. The base is hollow by default, as the usual bins
have it: under every compartment each foot is a well down to 0.8 mm above the bed (3 mm
over magnets), its walls 1.2 mm inside the foot's slopes, the floor above only bridging
the gaps between the feet -- a 2x1x6 bin takes about half the plastic of the standard's
solid base and holds more; where a divider crosses a foot it carries on down into the
well. Off (and with screw holes), the solid base with its floor at 7 mm. Baseplates to drop them into: an open 5 mm frame or one
with a floor (magnet holes under each bin corner, a countersunk screw hole per cell), and
"Fill a drawer" takes the drawer's inside and adds a solid margin round as many cells as
fit. The panel draws the part from above and cut front to back while it is set up, says
its size, its plastic and what each compartment holds, and every change rebuilds the
placed one as one undo step; **File > Export Selection as 3MF** hands a slicer one closed
part. The numbers are the standard's as the reference implementation
(gridfinity-rebuilt-openscad) has them -- feet 0.8 / 1.8 / 2.15 mm, the lip 0.7 / 1.8 / 1.9
with its point rounded, floor at 7 mm, walls 0.95, dividers 1.2 (`sandbox/src/Gridfinity.hpp`).
Every surface is rounded rectangles lofted along a profile and the flat faces filled
between them (`sandbox/src/SolidBuild.hpp`, shared with the cable holders), so the bin is
closed by construction, no boolean operations. `gridfinitycheck`
builds bins and plates in many settings and measures them: every edge crossed once each way,
sections that never cross, volumes against the profile worked out by hand, the feet in a
plate's cell (resting on its slopes, 0.25 mm off elsewhere) and on another bin's lip, the
holes where the standard puts them; with an out dir it writes sections as PNGs and .3mf
files.

### Cable holders

**View > 3D Print > Cable holders**, or one of the five in the Add menu's 3D Print list:

- **Cable comb** -- a bar with a row of seats the cables snap into: free-standing, on an
  adhesive pad (a recess underneath takes it flush), screwed down (countersunk flanges) or
  on magnets.
- **Desk cable clip** -- the same bar on a clamp that hooks over the desk's edge, so
  charging cables stay up when unplugged; the lip under the desk leans up a little and
  springs against it.
- **Cable tray** -- a channel screwed under the desk for power strips and cable runs, the
  front wall half height so cables go in from the front, round outlets in the floor.
- **Cable hook** -- for coiled cables and headphones, on a wall or under the desk.
- **Cable winder** -- a flat bone to wind an earphone or charging cable round, a slit at
  each end that holds the cable's ends.

The seats are keyholes: every seat its own diameter ("3.5, 5, 8" in the panel, the cable's,
plus a clearance) and a neck narrower than it (a share of the seat, 100 % for an open U),
so a cable is pressed in and stays. Each seat can carry a label, raised 0.6 mm on the front
under it as a second part for a second colour. The edges a cable touches and the top edges
are rounded front and back -- the outline drawn in step by step towards the faces -- and so
are the winder's. The panel draws the part from the front, the side or from above as fits
the kind, says its size, its plastic and how it lies on the bed best, and every change
rebuilds the placed one as one undo step; **File > Export Selection as 3MF** hands a slicer
the holder and its labels as two closed parts in two colours (`sandbox/src/CableHolder.hpp`,
built on `SolidBuild.hpp`). `cableholdercheck` builds every kind in many settings and
measures them from the meshes -- closed solids whose sections never cross, the seats as
wide as the cable and the clearance and the necks as narrow as asked, the clip's bar and
clamp one piece with the desk's thickness between plate and lip, the tray's inside, the
hook's plate cut by its screw holes, the winder's notches, the labels standing in front --
and with an out dir writes the drawings as PNGs and .3mf files.

### Pen holders

**View > 3D Print > Pen holder**, or **Pen holder** in the Add menu: a pen holder that
takes as little plastic as it can and holds nothing but pens.

- **A honeycomb** -- one hexagonal cell a pen, the walls between two cells shared and two
  lines of the nozzle thin (0.9 mm for a 0.45 mm extrusion): sliced with two walls there is
  no infill anywhere. The default -- seven pens, 50 mm high -- is about 15 g of PLA; the
  panel counts the grams and the metres of filament as you change it.
- **Pens only** -- a cell is the thickest pen plus its play and never more than 14 mm
  across its flats, so the widest thing that goes in at all (corner to corner, 16.2 mm) is
  narrower than the smallest euro coin on edge. No bowl, no compartment, and no shelf: the
  top is the walls' edges and nothing else.
- **No floor** -- every cell ends in a funnel that leads into a small drain: crumbs, pencil
  shavings, staples fall through to the desk, and turned over anything that is not a pen
  falls out. A pen's or a sharpened pencil's point stands in the drain's throat, which is
  kept long enough for the drain that its point stays clear of the desk. The funnels are
  shells leaning 45 degrees: under them the holder is hollow, so it prints standing without
  support and the bottom is no solid block either.

Round (rings of cells round one: 1, 7, 19, ...) or in staggered rows, on a thin foot to
stand steady or on the walls alone. The mouths can fall away at an angle -- to the rim
(a cone, highest in the middle) or to the front (the back highest) -- so the outer pens
stand out further and come to hand; the angle is kept to what leaves the shallowest cell
10 mm deep above its funnel, and the walls stay upright, only cut off by the slope. The panel draws it from above and cut through a cell,
every change rebuilds the placed one as one undo step, and **File > Export Selection as
3MF** hands a slicer one closed part (`sandbox/src/PenHolder.hpp`, built on
`SolidBuild.hpp`). `penholdercheck` builds round ones and rows in many settings and
measures them from the meshes -- closed solids whose sections never cross, every cell as
wide as the pen and its play and narrower than a coin on edge, open from the top to the
desk through every cell, the drains as wide as asked with a pencil's point above the desk,
every corner of the top on the slope asked for, a top no wider than a wall anywhere, hollow under the funnels, no face leaning out past 45
degrees -- and with an out dir writes the drawings as PNGs and .3mf files.

### Spider webs

**View > 3D Print > Spider web**, or **Spider web**, **Framed spider web** and **Corner
spider web** in the Add menu: a spider's web as one flat plate of threads that prints as
it lies, without support and without infill -- for a window, a wall or Halloween.

- **An orb web** -- radii from a hub, the hub's few tight turns, the open free zone round
  it and the capture spiral out to the frame: one thread wound round, not rings. Its
  threads droop between the radii towards the hub (the scallops a web is drawn with); the
  whole is as even as drawn with a ruler or as uneven as spun, a seed picking which, and
  can be torn -- a share of the capture threads missing.
- **Round** in a hoop with a loop at the top to hang it by, **framed** on a frame of a few
  straight threads with anchor threads running out from its corners to round pads (to tape
  or pin up), to loops or ending free, or a **corner** web: a quarter web between two
  walls, radii fanning out from the corner and threads draped across from wall to wall.
- **Printable by construction** -- the threads are a planar graph thickened exactly: two
  threads meeting at a knot share the corner between them, an end is rounded off, the hub
  and the pads are discs the threads run into. So the plate is one closed part with
  upright walls, no thread over another. Every thread is at least two lines of a 0.4 mm
  nozzle; the spiral is kept far enough apart that, droop and unevenness taken off, the
  holes between two turns stay 1.2 mm open; the radii are kept to what leaves the hub (or
  the corner) small. The default -- 150 mm round, 20 radii, 1.2 mm thick -- is about 8 g
  of PLA.

The panel draws it from above and counts grams and metres of filament, every change
rebuilds the placed one as one undo step, and **File > Export Selection as 3MF** hands a
slicer one closed part (`sandbox/src/SpiderWeb.hpp`, built on `SolidBuild.hpp`).
`spiderwebcheck` builds every shape in many settings and over 120 seeds and measures them
from the meshes -- closed and one piece, sections that never cross, every face level or
upright with the bottom as large as the top, as thick as asked, the narrowest hole at least
a millimetre across, the same seed the same web -- and with an out dir writes PNGs from
above and .3mf files. `FITZEL_WEB="round|frame|corner key=value ..."` places one for tests
(keys in `main.cpp`), `FITZEL_WEB_THEN` rebuilds it.

### Winter stencils

**View > 3D Print > Winter stencil**, or **Winter stencil** in the Add menu: a winter scene
cut as a stencil to hang in a window. One flat plate: the scene is a silhouette, the sky
and the lit windows are cut out, and the light behind it draws the picture.

- **The frame** -- round, a rectangle or an arch, with a band of its own width and a loop
  at the top to hang it by.
- **On the snow** -- hills along the bottom, firs of drooping tiers, a cabin with lit
  window panes behind a cross of bars, a lit door, a round window in the gable and smoke
  from its chimney in puffs, a snowman with a hat, twig arms, eyes and buttons cut out and a
  carrot nose, a fence of pointed pickets. A seed decides how the hills run and where
  everything stands.
- **In the sky** -- the moon's crescent, stars and snowflakes, each hanging from the top of
  the frame on its own thread, none above another: a stencil is one piece, so nothing
  floats.

It is drawn as a distance field -- shapes joined, windows cut, everything held inside the
frame -- then tidied as a cutter would: gaps narrower than 0.9 mm closed, openings that
hold no millimetre round filled, specks that hold on to nothing left out. The outlines are
traced (marching squares) and the plate made of them, its top and bottom filled band by
band between level cuts that run through every opening. Every line is at least 0.8 mm
(two lines of a 0.4 mm nozzle); the default, 150 mm round and 1.6 mm thick, is about 16 g
of PLA. The panel draws the plate dark against the light and counts the grams, every
change rebuilds the placed one as one undo step, and **File > Export Selection as 3MF**
hands a slicer one closed part (`sandbox/src/WinterStencil.hpp`). `winterstencilcheck`
builds every frame in many settings and over 75 seeds and measures them from the meshes --
closed and one piece, sections that never cross, every face level or upright with the
bottom as large as the top, as thick as asked, every opening at least 0.8 mm across, the
same seed the same picture -- and with an out dir writes PNGs and .3mf files.
`FITZEL_STENCIL="round|rect|arch key=value ..."` places one for tests (keys in
`main.cpp`), `FITZEL_STENCIL_THEN` rebuilds it.

### Terrain models

**View > 3D Print > Terrain model**, or **Terrain model** in the Add menu: a piece of the
scene's own landscape -- the world generator's hills, a sculpted valley -- as a model to
hold, from a square round the 3D cursor or where the camera looks; or from any heightmap
image (16-bit PNGs keep the fine steps of a real elevation tile). North stays north: the
model lies in the scene the way the land does, heights stretched as maps stretch them.

- **Relief** -- one solid, the ground sampled on a grid and walled down to a flat base;
  below the water level a still lake. The panel gives the heights where a filament change
  colours it as the terraces would be: water, meadow, hills, rock, snow.
- **Contour terraces** -- the kind of map cut from stacked sheets: the land between two
  heights a flat slab whose outline is that height's contour (marching squares over the
  grid, saddles joined by the cell's middle, closed along the square's edge), every slab
  its own part in its own colour -- the water blue at the bottom, then green, olive, rock
  and snow -- so a printer with several filaments prints the map in colour.

The panel draws the map as it will print, shaded from the north-west, with its scale and
the ground's heights; "Update placed" builds the model again from the terrain as it is
now, after the world generator ran again or after sculpting (`sandbox/src/TerrainModel.hpp`,
built on `SolidBuild.hpp`). `terrainmodelcheck` builds reliefs and terraces of made-up
landscapes -- hills round a lake, saddles, ridges running off the square, a plain, a
heightmap image -- and checks every part closed with sections that never cross, the
relief's ground at every sample as high as the land, the terraces' top over a point the
top of its slab, north and east kept, the slabs stacked without a gap, and one closed
part a slab through the 3MF export.

### Parametric design

**View > 3D Print > Parametric design**, or **Parametric part** in the Add menu: parts made
the way Fusion 360 makes them, in millimetres. Every button in the window is a picture with
its name and what it does in the tooltip (Fusion's pictures where Fusion has one, the
constraint glyphs in the sketch too); words are left for numbers and names. Across the top
the tools that add the next feature, under them the timeline -- every feature in the order
it is built, its picture in its colour, a rollback marker to drag, the right-click menu to
suppress, move or delete it: **Sketch**, **Extrude**, **Revolve**, **Box**, **Cylinder**, **Sphere**, **Torus**,
**Hole** (plain, counterbored or countersunk, at every lone point of a sketch, through or
blind with a drill point), **Shell**, **Pattern** (a row, a grid or round an axis) and
**Mirror**, of features or of a whole body. Each makes a new body or joins, cuts or
intersects one. Left the part, drawn in the window and turned with buttons; a click on a
face picks it to sketch on, to leave open in a shell, to mirror across. Right what the
selected feature is made of, the parameter table, the variants and the bodies with their
volume and weight in the chosen filament. Docked narrow, the view stacks over the
properties instead.

A part is a scene object like any other. The window edits whichever part is selected --
click one in the viewport or the Hierarchy, no "edit" step. The first click picks the whole
part (its root is as big as it: the gizmo moves and turns all of it), a second click on the
same spot its body. The Inspector shows the part's variant and parameters on the root and
on every body, with buttons that open the window on it and frame it in the viewport, so a
part placed from a prefab is made wider or switched to its M4 variant without opening the
window. A new part is framed when it is placed (millimetres in a scene of metres).

A sketch opens flat over the part as it stood before it, cut by the sketch's plane. Lines,
rectangles, centre rectangles, circles, arcs, points and fillets are drawn with the mouse
(keys L R C A P F D); a line within a few degrees of level comes out horizontal, a click on
a point joins it, a click on a curve puts the new point on it. Constraints come from the
selection with one click -- coincident, horizontal, vertical, parallel, perpendicular,
tangent, equal, midpoint, symmetric, concentric, on curve, fix -- and are refused when
they contradict the sketch or hold already. Points still free are drawn blue, the rest
white, and the window counts the degrees of freedom left. Dimensions are expressions:
typing `Wall = 2.4` into one makes the parameter and the dimension reading it.

Every field takes an expression with units: `Width / 2 + 3 mm`, `1 in`, `atan(H / W)`, `N >
3 ? 2 mm : 1 mm`. Change a parameter, a dimension or the active variant (an M3 and an M4
version of the same bracket, a small and a large one) and the whole timeline is built
again.

What it does differently from the original:

- **Nothing fails to compute.** The solids are signed distance fields
  (`sandbox/src/CadSdf.hpp`): a cut, a shell or a fillet where a boss meets a plate is
  arithmetic that holds for every shape, so no parameter value makes a feature give up.
  A feature that *is* wrong -- a sketch without a closed region, a name nobody defined --
  says so on its own row in red, and everything after it still builds.
- **No topological naming problem.** A face is named by what made it ("the end cap of
  Extrude 1", "the side swept from line 17", "copy 3 of that"), and those names survive
  every change of every number: a sketch on a face stays on it when the part grows.
- **Rounding where the edge comes from.** An extrusion rounds its own start and end
  edges; a feature that joins or cuts says how its seam with the body is filleted or
  chamfered. A sketch fillet keeps the corner it rounds as construction lines, so the
  dimensions measured to the sharp corner still hold.
- **Variants** belong to the design, and "Write every variant" puts a 3MF of each next to
  each other.

The part is meshed for the scene and the slicer on a worker thread: a draft at once, then
the chosen quality; when it lands, the placed part is rebuilt in place as one undo step
(an undo in the scene is followed by the window). In place means the same objects: their
place in the hierarchy, a material picked for a body in the Inspector, a collider made
dynamic, a script, the objects hung on the part all stay, and the design's origin stays
where it stands in the scene when the part grows. The mesher (`sandbox/src/CadMesh.hpp`) samples
only the blocks of space the surface runs through, puts the creases back where two faces
meet, draws every flat face again from its outline, and simplifies the curved ones within
0.01 to 0.05 mm, so a box is a dozen triangles and every body is a closed manifold.
`cadcheck` builds blocks, pockets in faces that must follow the face when the block grows,
plain and counterbored and countersunk holes, revolutions, shells, patterns, fillets by
Pappus' rule, drafts, mirrors, intersections and the demo bracket in its three variants,
and compares every volume with one worked out by hand; it also checks expressions and
units, the sketch solver's degrees of freedom and its refusals, and regions of crossing
and nested curves. `cadpanelcheck` drives the window with the mouse: a face picked, a
sketch drawn on it, a dimension typed as a new parameter, a fillet, a drag, the sketch cut
through the block, undo in the scene; then the part as a scene object (picked before its
body, rebuilt in place keeping material, collider, children and origin, the window and the
Inspector card following the selection) and pictures of the window wide, narrow and with
the card. `FITZEL_CAD="demo [sketch=<n>]"` places the demo
bracket (or a design saved as JSON) when a scene opens.

### Offline render (path tracer)

**View > Presentation > Render.** Frame a shot in the viewport, press Render, and the
scene is traced properly: light that bounces, shadows with real penumbrae, reflections
from the geometry rather than from a probe, and a lens that can be opened until the
background falls out of focus. Minutes rather than milliseconds -- this is for the
picture you show somebody, not for the game.

![A car rendered offline: soft sun shadow, HDRI horizon, and its own colour bounced onto the ground](images/pathtraced-car.png)

That patch of warm light on the ground beside the front wheel is the point of the whole
thing. Nothing in the raster path can put it there: it is the car's own paint lighting
the ground it stands on, and it costs a bounce.

The raster path buys its frame rate with approximations that are invisible at speed and
obvious in a held image. Reflections come from a 256-pixel cube captured a few frames
ago from somewhere near the camera; ambient light is one flat colour or a blurred
convolution; nothing bounces, so a red car on grey tarmac casts no red onto the tarmac.
A screenshot inherits every one of them, and a store page is looked at for minutes.

It shares the raster path's vocabulary on purpose -- the same albedo/roughness/
reflectivity a material already carries, the same range-limited lamp falloff, the same
sRGB-to-linear step, the same ACES curve, **and the same colour grade**. That last one
is not a nicety: the viewport never shows a raw tonemap, `composite.frag` grades every
frame on its way to the screen, and the project's defaults are nowhere near neutral
(saturation 1.35, a warm white balance, a contrast lift). A render reads as *the same
scene, better lit* rather than as a different game, and where the two differ it is
because the approximation was the difference.

- **The scene comes from the render queue**, not from the scene file. By the time
  anything reaches `Renderer::submit` it is just a mesh, a material and a place, so
  terrain, roads, bridges, loops, decals, splines, city towers and imported models are
  all harvested by one piece of code -- including systems written after it.
- **The sun has a size.** One slider, and every shadow edge in the picture stops being
  the hard line a shadow map draws. It is the most effective setting here for not
  looking like a screenshot.
- **The rest of the world is rebuilt, not skipped.** Grass, trees, flowers, the lake and
  the rivers, the far mountains, birds and fish, particles, spray, pollen, rain, the
  clouds' shadow and the sky itself are each drawn by their own shader from data that
  never reaches the render queue. The tracer regenerates them on the CPU from that same
  data (`GrassTrace`, `WorldTrace`) -- the forest field's placements with the species'
  own meshes, this frame's creatures, the river runs, the far terrain's height function
  -- and the panel's **World** switches take any of them out of a shot that wants less.
- **A forest costs memory once.** A mesh drawn many times -- every tree of a species,
  every fence post, a repeated prop -- is kept once and placed per copy, and walked
  through a two-level accelerator. A valley with 130,000 trees is fifteen billion
  triangles as the camera sees them and a few million in memory.
- **The distance limit is the render time** for the things standing on the ground. It
  is a radius, not a frustum cull: what is behind the camera still shows up in the flank
  of a car. The terrain itself is never cut -- the far mountains leave a hole for it, and
  a ground cut short opened a gap the lake showed through.
- **The image refines while you watch it** and Stop keeps what has arrived, because
  "how many samples does this shot need" has no answer except watching one.
- **Saving writes a linear `.exr` beside the PNG**, since the PNG has already been
  through the tonemap and cannot be graded back out of it.

The terrain is coloured the way the shader colours it: a heightfield has no UVs worth
the name, so each painted layer claims the ground whose height *and* slope fall inside
its band, projected triplanar and cross-faded where bands overlap, with hand-painted
weights overriding. One thing comes out better offline than on the GPU -- the noise that
jitters the band edges has to be faded out in the shader wherever a pixel covers more
than one period of it, while the tracer takes tens of jittered samples per pixel and so
resolves it instead.

Past its bands the ground is coloured as `lit.frag` colours it: the meadow's own colour
where the traced grass ends, dried to straw where the moisture map says so, and the
forest floor under the ecology's stands. The far mountains take `farterrain.frag`'s
colours -- meadow, alpine grass, forest, scree, rock by slope, snow above a wandering
line -- and its aerial perspective. Water is glass with a *body*: light is absorbed per
metre it travels and replaced by the water's own colour, so a ford shows its stones and
a deep pool shows its colour.

Not traced, and said so in the panel rather than left to be noticed: wind (everything
stands at rest except the grass, which is posed at the still's instant), the lake's
waves (the surface is a true mirror), volumetric fog volumes, and the terrain layers'
normal maps, so the ground is the right colour and lit as the smooth surface it
geometrically is. Where the viewport uses a stand-in the tracer does not need -- tree
impostors and billboards past a hundred metres -- it traces the real mesh instead, which
is why a species whose billboard does not match its model looks different in a render.

**Checking a render without the editor.** A shot list takes path-traced stills as well
as raster ones: `sandbox.exe --play <project> --shots <list> --shots-out <dir>
--shots-trace <samples>` writes `<name>_traced.png` beside every `<name>.png`, and a
`<name>_traced.txt` with the harvest's report; `--shots-trace-gpu 1` renders the same
harvest on the GPU tracer too (`<name>_traced_gpu.png`), and `FITZEL_SHOTS_SHOW=1`
switches the stills to the base-colour view.

#### When a render disagrees with the viewport

It will, and the reason is never visible in the finished picture: a wrong texture, a
wrong material, wrong light, a wrong tonemap and a wrong grade all produce a plausible
image. So the panel is built to be asked rather than stared at.

**The report** under the progress bar says what the harvest actually found -- triangles,
meshes, how many draws they served, textures and how many were downsampled, what was
culled -- and then, as notes, every way the render differs from the viewport by design,
plus the numbers it is working from: which sky (a panorama with its size and intensity,
or the scene's flat ambient as a gradient), the exposure, the full grade, the sun's
colour and disc, the fog density, the lamp count. Most "why is this wrong" questions are
answered by reading that line.

**Diagnose > Show** removes everything after one stage, so the first view that looks
wrong is the stage that is wrong:

| Mode | Answers |
| ---- | ------- |
| Base colour only | each surface's own colour -- no light, no tonemap, no grade. Right here and wrong in the full render means the textures are fine and the lighting is not. |
| Normals | whether a transform sheared or flipped a surface. |
| Depth | whether geometry is where it appears to be. |

And when the sky is in question, `capturecheck` writes a panorama out three ways --
straight from the buffer, through the tracer's direction lookup, and traced -- which is
the only way to settle it, since a map is otherwise only ever seen through the tonemap,
the grade and whatever the light did on the way.

Renders are saved into `<project>/renders/`, numbered, and the panel prints the folder
before you press the button.

`sandbox/src/PathTrace.hpp` is the tracer and touches no GL at all -- which is what lets
`pathcheck` below test it against known answers. `PathTraceCapture.hpp` is the half that
reads the GPU, and `capturecheck` tests that.

### Strahl: scenes written for the tracer

**View > Presentation > Strahl**, or `build/linux/bin/strahl scene.strahl` on the command
line. The Render panel takes the game's scene as it stands; Strahl is the other way in: a
scene *written* for the tracer, as text, in the line of POV-Ray's scene description
language -- with what thirty years of languages have learned since. Language reference:
[docs/strahl.md](docs/strahl.md).

![CSG traced exactly: a cube cut by a sphere and three bores, a lens, nuts, a glass bubble, merged glass](images/strahl-csg.jpg)

```strahl
difference {
    intersection { box { size: 1.4 }; sphere { radius: 0.95 } }
    cylinder([0, -1, 0], [0, 1, 0], 0.3)
    cylinder([-1, 0, 0], [1, 0, 0], 0.3)
    cylinder([0, 0, -1], [0, 0, 1], 0.3)
    material: chrome
    rotate: [0, 35, 0]
}
```

- **The geometry is exact.** A sphere is a sphere, a plane goes to the horizon, a hole is a
  true cylinder at any distance and any resolution: the tracer gained analytic primitives
  (sphere, box, plane, disc, cylinder, cone, torus) and constructive solid geometry
  (`TraceShapes.hpp`) beside its triangles. A CSG surface is found by walking the operands'
  crossings along the ray and keeping those the rule allows, so differences of
  differences compose and a glass `merge` has no surfaces inside it.
- **A pattern is a function of the point.** `color: fn(p) => mix(a, b, noise(p * 4))` --
  and so is a roughness, a metalness, an emission, a bump map, and an isosurface's field.
  These are compiled once into a small vec3 bytecode (`TraceFunc.hpp`) and run per ray
  without the interpreter; everything that does not depend on the point is worked out at
  compile time by the interpreter itself, so a function may call functions that return
  functions, build colour ramps, load images. The prelude's patterns (marble, wood,
  granite, bricks, tiles, ...) are written in Strahl and compile like the script's own.
- **A real language.** `let`, functions with defaults and named arguments, closures,
  `for`/`while`, `if` as an expression, vectors with swizzles, `import`, matrices. A
  function that makes objects returns them, so `ring(12) { translate: [0, 1, 0] }` moves
  the lot; a block after any object is a changed copy of it.
- **Written while watching.** The window re-runs the script a moment after typing stops
  (on a worker, so a slow script never stalls the editor) and redraws a draft; an error
  underlines the place and leaves the last good picture standing. The camera is moved in
  the picture itself -- turn, look, pan, dolly, field of view -- and written back into the
  script's `camera { }` when the mouse lets go, as one undoable edit.
- **Completion that knows where it is** (`StrahlComplete.hpp`). In `sphere { ` it offers a
  sphere's properties, after `material:` the materials, after `bump:` the bump maps, in
  `marble(` the parameters by name with the signature above -- then the script's own
  lets, fns and parameters, its imports', the prelude's and the built-ins. The
  documentation beside each is the comment above its definition. No parse to lean on: a
  bracket-aware scan of the unfinished text says where the caret stands.
- **A reference in the editor** (Help > Strahl Reference, `docs/strahl.md`), as the Lua one
  is: chapters, a search, and a table row for every keyword, kind, property, function and
  value. F1 in the script opens it on the name at the caret and scrolls to its row --
  `min(` to the function, `min:` to the property -- and `strahlcheck` fails when a name has
  no row or a row describes a call that is gone.

- **Isosurfaces to print** (`StrahlPrint.hpp`, `TraceMesh.hpp`). The Strahl window's *3D
  print...* or `strahl scene.strahl --3mf out.3mf` meshes the scene's solids -- a gyroid
  lattice cut to a sphere, a noise rock, metaballs, any CSG -- into a 3MF for the slicer, a
  part per shape, coloured by its materials. Meshed from the solid's own inside test with
  marching tetrahedra, so the surface is closed and manifold by construction with every
  corner bisected onto the real surface; creases (a cut, a nut's edges) are put back from
  the exact normals by splitting the edges that cross them.

- **POV-Ray scenes** (`PovImport.hpp`). *Open... > Import POV-Ray scene...* or `strahl
  scene.pov` reads a `.pov` with its `.inc` files -- the standard ones of a POV-Ray
  installation too -- and writes the scene as a Strahl script. POV-Ray does its work while
  it parses (`#declare`, `#macro`, `#while`, includes spliced in anywhere), so the import
  runs the directives the same way, down to `rand()`'s numbers and `trace()` asking the
  objects themselves. Every object type becomes an exact shape, an isosurface or a mesh;
  pigments, normals, finishes, layered textures and warps become functions of the point,
  with POV-Ray's patterns, waves and `f_*` functions rebuilt in `strahl/povray.strahl` and
  their statistics measured against POV-Ray 3.7. Lamps keep their brightness over distance
  and the picture its gamma, so it comes out looking like POV-Ray's -- with light that
  bounces. An `.inc` on its own becomes a library to `import`. What has no counterpart
  (media, photons, fractals) is said at the top of the script.

![Twelve procedural materials: marble, wood, granite, hammered gold, brushed steel, patina, nested checker, lava, frosted glass, car paint, tiles, ceramic](images/strahl-materials.jpg)

Not covered: the GPU tracer never sees Strahl's exact shapes or pattern functions, light
through glass is not focused into caustics, and emissive objects light the scene only by
being bounced into (a `light` with a radius is the low-noise lamp). Eight examples live in
`sandbox/strahl/examples/`, one of them a POV-Ray scene with its include, and `strahlcheck` below holds the language to known answers.

### S.T.A.L.K.E.R. levels

`stalkerimport` reads a level straight out of an installed game's X-Ray `.db` archives
(Clear Sky, Call of Pripyat, the 2025 Enhanced Editions) and writes it into a project: the
level as a GLB of map cells with its textures (the terrain's detail maps baked per cell),
the physics props `level.spawn` places, and a scene with the level's lights and a player
start. With it comes the level's life: its stalkers, traders and mutants as skinned figures
with the game's animations (each walks its patrol path, sits at its camp fire with a guitar,
stands guard or roams and bites), the anomalies, radiation and mine fields, the level
changers that lead into the next converted level, and the game's sounds -- the level's own
sources, the ambience, the music, the voices -- played by Lua the converter writes into
`scripts/stalker/`. Escape takes about five seconds, all eighteen levels of Shadow of
Chornobyl EE about 30. How to run it, what each X-Ray shader becomes, what the logic does
and what does not come along (quests and dialogs, the baked lighting, grass):
[docs/stalker-import.md](docs/stalker-import.md).

### Baked light (probe grid)

**Render panel > Baked light > Bake.** The same tracer that makes a still fills a grid
of probes over the world, each storing what arrives there as an L1 spherical-harmonic
band. `lit.frag` looks it up by world position, and it replaces the flat ambient colour.

That colour is the thing worth replacing. One value, applied to every surface in the
world: under it the inside of a tunnel is exactly as bright as an open field, and the
SSAO pass exists largely to paper over the difference. A probe under a bridge has no sky
above it and says so; a probe beside a red wall comes back red on the side facing it.

**The sun is deliberately not baked.** This engine runs a day cycle -- twenty-four hours
in four minutes by default -- so light baked with the sun in it would be a photograph of
one moment that the game contradicts within seconds of pressing Play. What holds still is
the sky, the static lamps and everything those bounce off. That goes in the grid; the
direct sun stays dynamic exactly as it was.

**A grid rather than lightmaps**, and the reason is not only that it is less work. A
lightmap needs every static surface given a second, non-overlapping UV set with padding
between charts -- an unwrapper, a new vertex attribute through every mesh producer in the
engine, an atlas, seam dilation. A grid is sampled by world position, so no geometry
changes at all. And it does something a lightmap structurally cannot: **moving objects
pick it up too.** A car driving under a bridge goes dark, and takes the colour of the
tarmac it is over.

Baked light is saved beside its scene in `lightgrids/`, and the shipped player loads and
lights from it without linking a line of the tracer that made it -- only the bake is
editor-only (`LightGridBake.cpp`); `LightGrid.cpp` is runtime.

Three volumes go to the GPU, one per colour channel, because a channel's four
coefficients fit an RGBA texel exactly -- which is what lets the hardware interpolate
between neighbouring probes for free. Packing all twelve into one volume would blend
across coefficient boundaries. Probes that landed inside solid geometry are detected (most
of their rays leave through the back of a surface) and filled from their neighbours,
because an unfilled one is a black spot that smears into every surface near it.

**Light stays on its side of a wall.** The hardware blends the eight probes round a point
whatever stands between them, and a probe over a ceiling sees the open sky: upstairs in a
house that ran down the top of every wall as a bright band. So each probe also records
how far it sees along each axis (five rays a direction, the farthest counts, so a railing
post is not a wall), in a fourth volume; `lit.frag` drops the probes that stop short of the
point and lets the others share their weight -- where all eight see it, which is most of
the world, it is the hardware's blend as before. The same reach keeps the bake's
smoothing (two passes over the six neighbours, against the noise of rooms lit through a
window or a strip of emissive light) from reaching through walls. The probe budget
(200,000) grows the cells alike on every axis, so a dense grid never ends up tall-celled.
Grids baked before this (`FGRID1`) still load, as probes that see everything: lit exactly
as before until baked again. `lightgridcheck` checks the layout, the reach, a closed room
staying dark and the file.

### Offline checks

Several things here cannot be judged from inside the editor, and each has a small
console program that renders or measures it on its own. They are built alongside the
game; none of them ship.

`check-all.bat` runs the ones that have a verdict and prints a line each -- quiet
while they pass, and the failing tool's own output where one does not. It runs them
from the repository root, which they need (they resolve `content\`, `images\` and
`sandbox\assets\` relative to it), and sends everything they produce to
`build\checks\`. Left out by default and added by `--all`: `audiocheck`, which
plays sixteen audible seconds, and `skycheck` and `fogcheck`, which are ways of
SEEING and cannot fail. `--build` builds first.

### Behaviour: what an object does, drawn

![The Behaviour window while the game runs: the nodes that just ran are lit](images/behaviour-graph.png)

The **Behaviour** window (*View > Presentation*) is an event graph for the selected
object, for the people who think "when the player comes near, open, wait two seconds,
close" rather than in `if` and `local`. An event on the left -- *On Start*, *On Update*,
*Every*, *On Key*, *On Click*, *Player Near* (enter and leave), *On Message* -- sets off
the steps wired to its white output: move, turn, look at, walk toward, show or hide,
colour, spawn a prefab, play a sound, score, HUD text, push a physics body, fire a
trigger of the object's animation graph, send a message to another object's behaviour,
set a variable. Flow nodes -- *Branch*, *Sequence*, *Delay*, *Do Once*, *Flip Flop*,
*Gate*, *Chance*, *Repeat*, *Cooldown* -- shape the order, and value nodes (positions,
distances, maths, compare, random, a wave over time, variables) are wired into the
inputs from below, or a value is typed into the node. Six templates start an object off:
turn round, bob up and down, follow the player, patrol, click to collect, blink when near.

It is not an interpreter. At Play the graph is **compiled to Lua** and runs through the
same `ScriptSystem` as a script -- its own environment, the same `game` API, an error
stopping only that behaviour -- so the exported game needs nothing new to run it and
*Show Lua* shows exactly what will run (and is the way on to a hand-written script when a
behaviour outgrows the graph). The graph lives on the object's **Behaviour** component,
so it travels with a duplicate, a prefab and an undo step; *Copy* / *Paste* gives
another object the same one. While the game runs, every node lights up as it runs and
the variables show their values -- watching the flow is how a wrong graph is found.

Dragging is offered and never required: a wire is a drag from pin to pin or a click on
each; a wire let go on empty canvas opens the node menu with only the nodes that fit, and
the new node arrives wired; every wire can also be chosen from a list in the node's
settings; *Lay out* places all nodes by what leads to what. Exec outputs lead to one
place and data inputs take one wire, a value can never be made of itself, and a loop
with no *Delay* in it stops with a reason after 10 000 steps instead of hanging the game.
`behaviourcheck` plays every template and a set of graphs out against a small world in
code (`sandbox/src/Behaviour.hpp` has the reasoning; `FITZEL_BEHAVIOUR=<object>|<template>|play`
opens one for a screenshot), and `projectcheck` runs behaviours headless with the scripts.

The table below is what each one is for; run them singly while working on that
one thing.

| Tool | What it answers |
| ---- | --------------- |
| `shadercheck <shaders>` | Does every shader still compile? A broken one costs its effect *silently* -- the Release editor is `/SUBSYSTEM:WINDOWS` and has nowhere to print a compile error to. Exits non-zero. |
| `animcheck` | Do keyframe tracks hold the value they were given, and find their property again after a save? A track resolves its field by id and string every time it plays: aim it wrong and it writes a plausible number into a plausible place, lose it and it does nothing -- and both look, on screen, like an author who has not keyed anything yet. Sampling, clamping at the ends, discrete properties stepping, the snap grid, and a clip written to JSON and read back binding to the same fields. |
| `prefabpkgcheck` | Does a prefab exported as a zip arrive in another project with everything it needs -- and leave that project's own files alone? Builds two real projects in a temp folder: the model keeps its GUID, the sound only a script names comes along, the engine's own content stays behind, the project's own "Default" is used rather than twinned, a different file of the same name is not overwritten but brought in renamed with the prefab pointed at it, the same package twice writes nothing, a newer version replaces the old (kept as `.bak`), and a zip that would write outside the project is refused. `--export`/`--plan`/`--apply` look at real projects. |
| `behaviourcheck` | Does a behaviour graph do what its picture says? It is compiled to Lua and run by the real `ScriptSystem`, so a wrong wire or node simply makes an object stand still. Every template and graphs built in code are played out against a small world -- positions, a player, a mouse, keys: Move Toward arriving and not overshooting, Patrol walking out, waiting and back facing its way, a Delay waiting, messages arriving once and to everyone who listens, Cooldown, Repeat, Do Once, On Key pressed and held; the wiring rules, save/load, a runaway loop stopping only its own behaviour, and the live readout the editor shows. |
| `graphcheck` | Does the animation state machine go where its arrows say? An FSM fails by SITTING somewhere: a trigger never cleared races through every arrow that tests it, an exit time measured against the wrong length holds a door shut forever, and both look like a graph nobody finished drawing. Plays out machines built in code -- triggers fired and consumed, `Any State` outranking a state's own arrow, ordering deciding between two ready arrows, a graph saved and reloaded behaving identically. |
| `viewcheck <project> [out.png]` | What does the scene actually LOOK like? Loads a project and renders its objects offscreen to a PNG, through `scenesubmit::submit` -- the same code the editor draws through, which is the whole reason that function was lifted out of `main()`. No terrain, sky, water or post chain yet: this is the objects on a flat ground colour, which is the view for a question about a material, a mesh or a stroke of paint. Prints what it drew and what it skipped, with each object's material, because the first question about a surprising picture is always whether the scene is what you think it is. |
| `skycheck <out> <shaders>` | What does the sky actually look like? Renders `sky.frag` alone, from cameras pointed where the clouds are. |
| `fogcheck <out> <shaders>` | What does the volumetric fog actually look like -- and what is in the field it is made of? |
| `shotcheck` | Does the multishot camera keep its subject in frame and its eye out of the ground -- over a parked car, a fast one, a lorry, a slope and a desk toy? This is the one fault you cannot see in the editor, because the editor shows you the picture from *inside* the mistake. Exits non-zero. |
| `citycheck` | Does any generated building overhang the kerb? A tower over the road is a wall you hit at speed on a stretch that looked clear. Exits non-zero. |
| `towncheck` | Does a generated town keep off its own streets? Every preset laid on a slope: one street per grid line, no lot on a carriageway, pavements beside the road and level with it, lights and stops on the pavement, lights only where the town is a city, bridges over water -- and street lamps on the pavement facing their street, none doubled, picked by weight. Exits non-zero. |
| `trafficcheck` | Does the town's traffic behave for five simulated minutes -- moving, never rear-ending, never through a red, buses calling at the stops, people on the pavements -- and do crashes and wrecks do what they should? `trafficcheck model.glb clip` shows how a real walk clip is cut into stride pairs. Exits non-zero. |
| `modifiercheck` | Is every modifier's result what it must be whatever it looks like -- closed, wound outward, paint and face materials carried -- and do the hand-worked numbers hold (a Catmull-Clark cube corner on 5/18, a hollow box of volume 1 - 0.8³)? The stack saves, loads, copies, and evaluates again only when it changed. `modifiercheck --entities out.json` writes demo objects to look at. Exits non-zero. |
| `pathcheck [out]` | Does the offline path tracer compute light correctly? Renders scenes whose answer is known in advance -- a white furnace that must come back at radiance 1, a shadow whose position is arithmetic, the same frame twice from one seed, and noise that must fall as 1/sqrt(n). Also pins the light-probe bake against answers a spherical harmonic gets exactly: a uniform sky reconstructs at 1 in every direction, a hemisphere at 1 / 0.5 / 0, and moving the sun must change nothing at all. A renderer is the worst thing to judge by eye: every wrong answer still produces a picture. Exits non-zero. |
| `strahlcheck [out]` | Does a Strahl script mean what it says, and does the picture match the script? Small scripts with known values (precedence, closures, defaults, where objects end up); every prelude pattern and a set of functions using every construct, run by the interpreter and by the compiled bytecode at hundreds of points -- they must agree; random rays against every primitive and CSG combination, checked against the shape's own inside test (a crossing must change inside to outside, its normal must point out, a ray that misses must not pass through the solid); a white furnace around an exact sphere at radiance 1; errors on the right line; what completion offers at a few dozen carets (a sphere's block, after `material:`, a call's named arguments and signature, nothing in comments and strings), and documentation for every kind, property and built-in; the camera written back into a script in each form a camera can take, and built where it was written; meshes for printing come out closed, wound outward, with the formula's volume, every corner on the surface and a box's edges sharp, and wear their materials' colours; what POV-Ray's language means (values POV-Ray 3.7 printed for the same lines), where an imported scene's shapes and colours are, a scene of every object type and a texture of every pattern built, errors named in the include they are in; every bundled example builds. With `out`, small renders of the examples. Exits non-zero. |
| `strahl <scene> [-o out.png] [-s n] [-D k=v] [--frames n]` | Not a check: the command-line renderer for Strahl and POV-Ray scenes (docs/strahl.md); `-o scene.strahl` writes a `.pov` as the script it becomes; `--3mf out.3mf [--mm n] [--cell mm]` meshes the scene's solids for a 3D printer instead. |
| `upscalecheck [out] [--models dir] [--python exe] [--comfy URL] [--picture in.png]` | Is the image editor's upscaler Real-ESRGAN? Reads the shipped weights (torch's zip format, the same weights in torch's old stream format and as .safetensors give the same tensors bit for bit; a pickle that would call `os.system` gives no tensors and calls nothing) and runs pieces of picture through all three networks and the denoise blend, against PyTorch via `tools/upscale-oracle.py` (spandrel, fp32; `FITZEL_TORCH_PYTHON` names a python that has it, a ComfyUI's venv does; without one that comparison is skipped): about 75 dB apart. Then the whole job: pieces with context give the same picture as one piece (≥ 55 dB, no seam over 24 levels), x4 without grain is exactly the network's picture, x2/x3/x1.5 the size asked for, a tiling texture still tiles, a soft alpha keeps its ramp and no black creeps in from see-through pixels, a cut-out keeps its area, the grain restore brings the source's detail back, a sticker on an empty layer only costs its own pixels, cancelling half way. `--comfy` runs a ComfyUI upscale model through the same job; `--picture` only enlarges one picture with every network. Exits non-zero. |
| `capturecheck [out] [panorama]` | Is the tracer handed the scene that was actually drawn? Builds a scene through the real engine types, submits it to a real `Renderer` and harvests it exactly as the Render panel does -- then checks where vertices landed, which way normals point under a non-uniform scale, what came back out of a texture, that a texture's alpha channel alone does not make an opaque material transparent, and that each terrain layer coloured the ground its band claims. Given a panorama as well, it writes that HDRI out twice -- straight from the buffer and through the tracer's own direction lookup -- which is the only way to settle "the sky is the wrong colour", since a map is otherwise only ever visible through the tonemap, the grade and whatever the light did on the way. Exits non-zero. |
| `iconcheck [png] [exe]` | Will Windows really use the icon "Export Game" wrote into the exe? Exits non-zero. |
| `proccheck [--scene dir]` | Is every procedural node kind closed where it must be, wound outward, with the face count worked out by hand -- and do the graph's rules hold (no loops, deleting a step closes the chain), the file round trip, every preset cooked whole, and the SVG node's drawings (holes by either fill rule, packed arc flags, transforms, classes, `<use>`, upright on every axis, extruded closed)? Exits non-zero. |
| `procpanelcheck` | Does the Procedural window do what a click promises? Drives it with real ImGui mouse and key events in a frame nobody draws: steppers and typed values, adding and wiring nodes, dragging and boxing them, curve point handles in the scene (also through a Transform and a Sweep further down), a node dropped onto a wire, the Delete key that never reaches the object, undo all the way back to the preset. Exits non-zero. |
| `retargetcheck` | Does every bone land where it belongs? Maps synthetic Mixamo, Unreal and BVH skeletons onto the humanoid template, writes a USD character as `.glb` and holds it against the USD posed (blend shapes too; `--usd file` for a real one), and -- where Blender and the test files are there -- converts a real FBX motion, compares the transfer bone by bone with a reference clip and loads the result back through the engine's loader. Exits non-zero. |
| `collidecheck` | Does a mesh collide as the shape that is drawn? Balls dropped on an L-shaped mesh land in the notch only if the collider is the mesh, not a hull; ramps, planes, a dynamic mesh, static imported models and whole model groups (a trough, a doorway) -- and a figure's capsule at walls, on bridges and up kerbs. Exits non-zero. |
| `ikcheck [--model a.glb ...]` | Inverse kinematics on a made-up skeleton in five rigs' naming: are the limbs found, does a two-bone chain reach its target with its bones' lengths kept and the knee bending the way it bent, do feet stand on steps, in holes and on slopes, and do hands go where they are sent and come back after the frame? With `--model`, the limbs of real figures. Exits non-zero. |
| `decalcheck` | Is a decal cut where it should be? Its footprint on a floor exactly, U and V 0..1 across it, the lift, nothing on a surface facing away or too steep, cut where a surface ends, receivers gathered from real entities (a crate's lid; a dynamic body and another decal left out; a plain primitive), the terrain's slope, one laid on the face a ray meets as the Add menu does (the side of a tank the Procedural window cooked, where the same box unturned takes nothing), a thrown hole's box on a wall, and the engine's bullet hole. No GL. Exits non-zero. |
| `camtexcheck` | Does a camera's picture land in the material that shows it -- drawn once per camera and size, at most 30 times a second, at the picture's shape, with the framebuffer and viewport put back and the link kept in a file? A real GL context. Exits non-zero. |
| `treecheck <outDir>` | Does the tree generator grow every preset finite, in range, at the height asked for and the same twice -- and does the `.glb` load back the way a vegetation species reads it? Draws each tree in the generator's studio to a PNG. |
| `audiocheck <wav> [--quick]` | Does the device give the engine more than one output channel? A mono output is the likeliest reason for a world with no direction in it. Before that, silently: does a sound stopped with a fade play again when asked? `--quick` runs only that. |
| `oceancheck` · `watercheck` | Does the sea have the wave height its wind asks for (Pierson-Moskowitz), does the shore map know where the coast is, does the wave sim stay stable, does a box float at its height? And what do the lake, a storm and a beach look like offscreen -- dry and in the rain, from the eye, a jetty and the editor's height? |
| `seqcheck` · `seqpanelcheck` · `seqaudiocheck` | Do shots cut where they should, do strips split, fade and survive a save -- does the panel do what a click promises -- and does the sound stay within 60 ms of the picture on a real device, over uneven frames, without being yanked back? |
| `usdcheck [file.usdz ...]` | Does USD come in and go out as it should: both encodings (text and crate) written and read back field for field, LZ4 and the integer coding, composition (sublayers, references, payloads, variants, inherits, a binding inside a referenced asset, time offsets and rates across arcs), every xform op and shape by where its corners land, Z-up centimetres into Y-up metres, a skeleton posed by its animation and a blend shape, an export as `.usda`/`.usdc`/`.usdz` loaded again? With files: what the reader makes of them. `--same a b`, `--usda`/`--usdc in out`, `--summary` and `--pose file seconds...` compare and convert; `sandbox/tools/usdoracle.py`, run in Blender's Python, gives OpenUSD's own answer for the same files. Exits non-zero. |
| `importcheck` · `pakcheck` | Is a crafted file refused rather than read: a glTF whose index runs past its vertices, whose nodes form a loop, whose `.bin` is short, whose image path leaves the model's folder; an archive with a lying header or a tail no entry accounts for? Are STEP, CUBICSPLINE, sparse tracks and a second skin read right? Does a pack fail on a file it cannot read instead of leaving it out, and does a damaged `.meta` keep its GUID? |
| `synthcheck` · `mixercheck` | Do the oscillators, envelopes, filters and effects measure what they should -- and do they survive NaN, infinity and nonsense in every dial without falling silent for good? Does a real test tone get through channel, send, bus and master? |
| `vst3check [--list \| --plugin NAME]` | Does the VST3 host find a plugin by loading it and from its `moduleinfo.json`, let its processor and controller find each other, cut a long block up, carry a parameter to the audio and the state into a second instance and through the desk's JSON? Does the mixer's audio thread run it and stop on bypass, and does its editor open in an X window, grow on request and live on the host's run loop? Against a test plugin built beside it. |
| `songcheck [--wav out] [--plugin NAME]` · `songpanelcheck [--png out]` · `songplaycheck` | Does a note of a song land on its sample -- on a synth patch and on a VST3 instrument -- and let go on its sample, does a loop come round on its bar, a trimmed or looping clip play what it shows, solo bring a MIDI part's instrument with it, an audio clip start on its bar resampled, a tempo change keep the beat? Does the window do what a drag promises (clips moved a bar, onto another track, copied, trimmed, split; notes added, drawn, moved, resized, their velocity painted; the loop drawn in the ruler; undo with the selection)? And does a Song Player in a project play the saved song on the device while a Lua script mutes a layer and changes the tempo? `--plugin` plays a few bars through an installed instrument. |
| `shattercheck` · `swingcheck` · `treefellcheck` | Does only the pane that was hit break, into shards that cover it exactly? Does a pendulum swing with its period, damp at its rate and keep its pivot -- and does a Newton's cradle send out as many balls as came in? Does a clearing leave the same trees a regeneration would? |
| `netcheck` · `llmcheck` · `agentcheck` | Does the relay hand every player the same orders in the same order, notice a desync and a player who leaves, and hold its limits against peers that do not play? Do a language model's answers come back to the schema? |
| `assistcheck [outDir] [url]` | Against a running Ollama: does a suggestion appear where typing paused in Lua and C#, does Tab take it whole and Ctrl+Z take it back, does it stop at a whole block? Does Ctrl+I change only the lines it was given, in one undo step, without the model's markers? Does the Assistant make a red, spinning crate and a bobbing script through its tools -- and does undo take it all away? Exit 3 without a server. `probe <file>` asks the Assistant each line instead and prints what it looked up, did and said. |
| `projectcheck <project> [--json]` | Does a game project hold together without a window? Every scene loads and finds the models, materials, scripts and sounds it names; every Lua script compiles; the start scene's scripts run headless for a few game seconds with keys pressed now and then, errors with file:line (marked when the line calls something the harness does not simulate); `--expect-log` / `--expect-entity` check what a game should do. The Leitstand's Fitzel agent runs it after every change. |
| `csharpcheck` · `cseditorcheck` | Does a C# project build, and do its scripts run against real entities and a real Lua VM? Does the C# editor do what a key promises, against the real language service? |
| `tramcheck` · `areacheck` · `imagecheck` | Do trams stop, open their doors and carry the people who get on? Does the area tree split, join and round-trip? Does the image editor's core paint, select and undo without a window -- and does Trace to SVG put the outline where the picture's edge is (square corners square, an anti-aliased disc to a quarter pixel) and write an SVG that reads back the same? |
| `webplayercheck [--no-window]` | Does a web export play in Test in Browser's window? The server reaches files under the export and nothing beside it (`..` plain or as `%2e%2e`, a drive, a backslash), sends `application/wasm` and the other types a browser insists on, and puts the cross-origin isolation headers and `no-store` on every answer, a 404 included; a 5 MB archive arrives byte for byte, 24 requests at once all answered. Then `webplayer --selftest` in the real web view: cross-origin isolated, `SharedArrayBuffer`, WebGL 2, shared WebAssembly memory and a worker writing into memory the page reads; and `webplayer --embed` as the Web view runs it: pictures through the shared file at the size asked and after a new one, the page's own colour as opaque RGBA, a click and a key sent as commands arriving as DOM events with point, key and code, the file gone after quit. Exits non-zero. |
| `customshadercheck [out]` · `shadergraphcanvascheck` | Does every shader template and every node of the graph catalogue compile, for each kind it is meant for -- with compiler errors on the user's own line, parameters that keep their values, files and graphs that read back as written, the example graphs built, and materials and post passes drawn, on OpenGL and on Vulkan (`FITZEL_RHI=vulkan`)? Does the graph canvas and the code editor do what a click, a drag or a key promises? |
| `worldcheck [--map]` · `geocheck` | Does every region come out right over a dozen seeds -- rivers falling to their mouth, places spaced by rank, suburbs at the city's edge, Autobahns on their 4 % with wide radii and no level crossing? Does a real place's railway lie on its formation, over its bridges and under the road bridges with room for the wires? `--map` draws a plan. |
| `citygamecheck [--scene file]` · `camcheck` | Does the city game's simulation hold on a made-up valley -- a real town taken over, plots zoned along its roads and off the river and the rails, sites started by demand and finished, money and calendar, pulling down, streets, save and load, and three years run without anything running away? With `--scene`, a real scene's starting numbers. Does the RTS camera open, pan, zoom, push at the screen's edge and climb over hills the same at any frame rate? |

The engine itself was **audited** in October 2026: every source read, 160 findings ranked
by severity, each with its line. All critical and high findings are fixed, and most of the
medium ones -- crafted glTF, pak and patch files are refused rather than read, physics
handles survive a second removal, NaN no longer silences a synth -- nearly every fix with
a test that fails without it. The report and its status are in
[docs/engine-audit-2026-10.md](docs/engine-audit-2026-10.md).

One habit these earned the hard way: **run a new check once against the broken state
before trusting it.** A regression test written for the path tracer passed against the
build that still had the bug -- its synthetic panorama was smaller than the sampler's
grid, so there was no mismatch left to catch -- and very nearly signed off a wrong
diagnosis. A check that has never been seen to fail is a check that has not been tested.

`skycheck` and `fogcheck` are not tests -- nothing in them passes or fails. They are a
way of *seeing*: the sky sits behind the panels and above the default pitch, and the
fog is half-resolution, tent-blurred, under bloom and a tonemapper and only visible
from inside the volume, so both had previously been worked on by reasoning about noise
functions and hoping.

`fogcheck` marches `volfog.frag` at full resolution against a synthetic depth buffer --
no half-res, no upsample, no post -- so what comes out is the field rather than the
filter, and a bank can be judged without a scene arguing about it:

![A fog layer with the sun behind it, marched on its own](images/fog-backlit.png)

It also writes three orthogonal slices of the baked 3D noise straight out, and that
dump is the part that earns the tool. The fog once had no vertical structure at all,
and from the shader's side nothing disagreed with anything: every band, every octave
and the worley lattice share one cell hash, and that hash (FNV-1a with no finalizer)
avalanches *upward*, so whichever coordinate is mixed last never reaches the low bits
`hashUnit` reads. The 64³ volume was a 2D field extruded along one axis, and a
horizontal slice of it said so in one look:

| Horizontal slice of the field | The layer it produced |
| ----------------------------- | --------------------- |
| ![Striped slice of the baked noise](images/fog-noise-slice-broken.png) | ![Fog in long parallel streaks](images/fog-banks-broken.png) |
| ![The same slice, properly three-dimensional](images/fog-noise-slice.png) | ![Fog in billowed banks](images/fog-banks.png) |

```sh
build/release/bin/fogcheck out sandbox/assets/shaders   # fogcheck.exe on Windows
```

Add new subsystems under `engine/src/` and their headers under
`engine/include/fitzel/`, then list the sources in `engine/CMakeLists.txt`.

## Shipping a game

"Export Game" writes a folder that runs: the editor-free `player.exe` under the
game's own name, a boot `game.json`, the licence notices, and -- unless the
switch is turned off -- one encrypted `game.fpak` holding the content instead of
browsable folders. What that folder is called, which scenes it carries and what
the loading screen looks like all come from **Game Settings**, stored per project
in `game.json` next to the scenes.

**Start as** is there too, next to the start scene, because the two are one
decision: which level opens, and what the player is when it does -- on foot at
the Player Start, behind the wheel of the scene's vehicle, flying its glider, or
watching, through the camera marked Main Camera or through the multishot camera
that cuts its own shots. The last two are how a game opens on an attract screen
rather than on a player. A mode the scene cannot provide falls back to on foot:
a game that cannot start the way it was configured should still start.

Two of those settings are about the thing somebody actually receives:

- **Icon** -- a square PNG. The export scales it to every size Windows asks for
  (16 to 256), builds the icon in memory and writes it straight into the copied
  exe's resources with `UpdateResource`. There is no `.ico` to make and no
  rebuild of the engine: the exe being branded was linked long before, which is
  the whole reason it is done this way. See `sandbox/src/IconEmbed.cpp`.
- **Installer** -- generates an [Inno Setup](https://www.innosetup.com) script
  for the finished folder and compiles it into a single `<name>-setup.exe`
  beside it, with the same icon, a Start-menu entry and an uninstaller. It
  installs per-user (`PrivilegesRequired=lowest`), so nobody is asked for admin
  rights to play a game.

  Inno Setup is a separate free install and is looked up on the machine -- the
  Game Settings dialog says up front whether it found one. Without it the export
  still succeeds; only the setup is skipped, and the status line says so. The
  generated script is kept in `%TEMP%\fitzel-installer\setup.iss` if a failed
  compile needs reading.

Both steps are deliberately unable to fail an export: an unbranded exe in a
working folder beats throwing away a ten-minute export over a picture.

**On Linux** the export ships `player/<game>` marked executable, a `<game>.png` icon, a
`<game>.desktop` template and `install-desktop-entry.sh`, which fills in where the game
lives and gives it a menu entry and its icon (`--remove` takes them out again). The
windows announce the game's own app id, so the desktop shows the right icon in the dock.

**Export for Web** (*File > Export for Web*, or `--export-web <dir>`) writes a folder for a
web server: `index.html`, the browser player (WebAssembly and WebGL 2, built once by
`web/build-web.sh` or `.bat`) and the game's `game.fpak`. The export is always packed and
trimmed, textures are shrunk to a per-game budget, saves stay in IndexedDB, and a service
worker makes the page cross-origin isolated on hosts that cannot send the headers
themselves. Screen-space reflections and contact shadows are left out in the browser.

**Test in Browser** (*File > Test in Browser*, **Web** beside Play, Ctrl+F5) makes that
export of the saved project and plays it in the **Web browser view** -- an editor any area
can show, like a 3D view; Test in Browser puts it where the 3D view in use was, *Close*
gives that area back. Done again, the page reloads. On Linux the page plays inside the
editor: `webplayer --embed` draws it in an offscreen GTK window (WebGL included, at the
page's own 60 fps), hands each picture over shared memory (`src/WebFrames.hpp`, a file in
`/dev/shm`) and takes the view's pointer and keys as commands, turned back into GDK
events; click into the page to give it the keyboard (Del, Ctrl+Z and the other editor keys
leave it alone then). *Own window* -- and *Inspector* (F12), which WebKit cannot show for a
page drawn offscreen -- move the same page into a browser window of its own, which is also
where it plays on Windows and macOS for now. It is `webplayer` beside the editor: the system's own web view --
WebKitGTK on Linux, WebView2 on Windows, WKWebView on macOS -- through the header-only
[webview](https://github.com/webview/webview) library, so no browser is built or shipped
(the program is under half a megabyte), and a small server in the same process that sends
the export the cross-origin isolation headers its threads need (no Python). "Click to
play" is pressed for you (`--no-autostart` leaves it), F5 reloads, F12 opens the web
inspector, the page's console lands in the editor's Log as `[Web] ...`, and "Web" beside
Play shows the page's frame rate. By hand: `webplayer <export folder | URL>`;
`webplayer --selftest` says whether this machine's web view can run an export. On Linux it
needs WebKitGTK (`libwebkit2gtk-4.1-dev` to build, `-0` to run); WebKitGTK only shows
`SharedArrayBuffer` with `JSC_useSharedArrayBuffer=1`, which webplayer sets for itself.

A pack never loses a file quietly: an unreadable, unplaceable or short file fails it, the
archive is written under a temporary name and renamed into place only when complete, and
the loose folders are deleted only after that.

## Licences

Every third-party component the engine links is permissive -- MIT, BSD-3-Clause,
zlib, Boost or MIT-0 -- so a game built with it can be closed-source and sold,
and nothing here places a condition on your own code. What those licences DO
require is that their copyright notices travel with the binary, which is what
[docs/third-party-licenses.md](docs/third-party-licenses.md) is for: the editor
build drops it next to the executable and "Export Game" copies it into the
exported folder.

That file is generated, never typed -- versions are read back out of
`cmake/Dependencies.cmake` and every licence text is copied verbatim from the
fetched sources, so it cannot drift away from what is actually built:

```
python tools/collect-licenses.py
```

Re-run it after bumping a dependency; it refuses to write a file for a
dependency it has never been told about.

The art, audio and models a game is made of are a separate question with a
separate answer, and this file says nothing about them. FFmpeg is not linked and
not shipped: the video importer, the recorder and the video sequencer run whatever
`ffmpeg` (and `ffprobe`) the machine has (see `VideoImport.cpp`,
`VideoSeqMedia.cpp`), which keeps its LGPL/GPL terms out of both the engine and
the exported game.

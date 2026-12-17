# Runtime sources: everything needed to load a saved project and render/simulate
# it at play time. Shared by the editor (sandbox) and the editor-free player.
set(SANDBOX_RUNTIME_SOURCES
    src/SceneGraph.cpp
    src/SceneSubmit.cpp
    src/PhysicsShapes.cpp
    src/MeshQuery.cpp
    src/main.cpp
    # What booting means (console, working dir, game archive, boot config,
    # content roots, core shaders), out of main(): the player boots the same way.
    src/Startup.cpp
    # Where this user's settings live (editor.json, imgui.ini, recovery/ ...):
    # the per-user data folder, not the exe's -- see UserDir.hpp.
    src/UserDir.cpp
    # Play's physics world: the scene's static colliders and the entities' bodies.
    src/PlayWorld.cpp
    src/Primitives.cpp
    # Editable meshes are RUNTIME, not editor-only: the shape is scene data, so
    # the shipped player has to be able to build and draw it too. Only the panel
    # that edits one is editor-only.
    src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
    src/ModelLibrary.cpp
    # Structured models matched to their files by part name on every load, so
    # a level edited and exported again in Blender arrives as it is now.
    src/ModelSync.cpp
    src/SandboxMath.cpp
    # The sun from a place, a date and a clock (the player lights its scenes too).
    src/SunPosition.cpp
    # Custom shaders (.fshader): a material's surface or a post pass, typed or
    # drawn as a node graph. Runtime: a shipped game draws its custom materials,
    # and a graph's code is made again from the graph on load.
    src/CustomShader.cpp src/ShaderGraph.cpp
    src/CameraPath.cpp
    src/ScriptSystem.cpp
    # C# scripts beside Lua: .NET hosted in-process, the game's .cs files one
    # assembly (CSharpHost.hpp). Windows and Linux.
    src/CSharpHost.cpp
    # Lockstep multiplayer for scripts (net.*) and the relay a player can host;
    # pooled, positioned one-shots for game.sound.
    src/NetSocket.cpp src/NetRelay.cpp src/ScriptNet.cpp
    # The game as a diorama in a room of raum, the 3D desktop (Linux only;
    # elsewhere a stage that never connects).
    src/RaumStage.cpp
    # A language model on this machine (Ollama) for characters that think:
    # llm.* and json.*, asked on a worker thread, polled by the script.
    src/ScriptLlm.cpp
    src/ScriptSfx.cpp
    # The mixing desk's runtime half: its layout, saved with the scene, and
    # making the engine's mixer graph follow it (the panel is editor-only).
    src/MixerDesk.cpp
    src/ReverbZones.cpp
    # Things a figure carries on its bones (game.attach): runtime, like the
    # scripts that hang them there.
    src/BoneAttach.cpp
    # The Synth component's players: runtime, a shipped game plays its music.
    src/SynthSystem.cpp
    # ...and the Song Player's: songs from the sequencer, played in the game.
    src/SongSystem.cpp
    src/ScriptBridge.cpp
    src/SaveData.cpp
    src/ProjectIO.cpp
    src/GameSettings.cpp
    # The circuit records. Runtime, not editor-only: the shipped player is where
    # a race is actually driven, and a record written nowhere is not a record.
    src/Leaderboard.cpp
    # The loading screen is RUNTIME: the shipped player is where a level
    # change would otherwise show a frozen window. Only the dialog that
    # configures it is editor-only.
    src/LoadingScreen.cpp
    src/PropertyMeta.cpp
    src/Component.cpp
    src/PrefabSystem.cpp
    src/VegetationSystem.cpp
    # The ground past the streamed ring, out to the horizon. Runtime: the
    # shipped player looks at the same mountains.
    src/FarTerrain.cpp
    # The cumulus deck's shadow on the ground.
    src/CloudShadow.cpp
    # The fauna: flocks, swallows, raptors, butterflies.
    src/Wildlife.cpp
    src/Motes.cpp
    # ...and the sound of the place: birdsong, insects, the wind in the leaves.
    src/Soundscape.cpp
    # A herd grazing in a meadow: a skinned model, each animal on its own clock.
    src/Herd.cpp
    # How a walk clip walks (its pace, its stride pairs): the herd and the
    # towns' people.
    src/WalkPace.cpp
    # Generated levels of detail for the trees (bark collapse, leaf thinning).
    src/MeshSimplify.cpp
    # The modifier stack on modelled meshes (subdivision, decimate, wireframe,
    # solidify, array): runtime, because a scene keeps the stack and the player
    # has to show the same result the editor does.
    src/EditMeshModifiers.cpp
    src/Modifiers.cpp
    # Procedural graphs (a small Houdini): the graph, its node kinds and the
    # component that carries it. Runtime so a scene with one loads in the
    # player without dropping the component -- the player never cooks; the
    # mesh it shows is the one the editor cooked and saved.
    src/ProcGraph.cpp
    src/ProcExpr.cpp
    src/ProcNodes.cpp
    src/ProcNodesBuild.cpp
    src/ProcNodesFurniture.cpp
    src/ProcNodesInterior.cpp
    # ...and the natural ones: noise, smoothing, facets, and a rock's maps
    # painted onto its own unwrapped faces (which is why the UV editor's
    # operations are runtime too).
    src/ProcNoise.cpp
    src/ProcNodesRock.cpp
    src/ProcRockTex.cpp
    src/UvOps.cpp
    # ...and the SVG node: a vector drawing's outlines as curves or filled
    # faces (ProcNodesSvg.cpp), read by Svg.cpp, filled by PolyFill (below).
    src/ProcNodesSvg.cpp
    src/Svg.cpp
    # Where the forest stands (shared with ecology.glsl), and the procedural
    # trees streamed from it out to the horizon.
    src/Ecology.cpp
    src/TreeField.cpp
    src/TreeImpostor.cpp
    # The grass field as data: where the blades are (shared with the streamer)
    # and what one looks like as triangles (the path tracer's half). Runtime,
    # because VegetationSystem is.
    src/GrassTrace.cpp
    src/TiledScatter.cpp
    src/RoadSystem.cpp
    src/RoadSet.cpp
    src/RoadBridge.cpp
    src/RoadTunnel.cpp
    src/RoadLoop.cpp
    # Where two carriageways meet on the level. Runtime, and for a sharper reason
    # than the rest: a junction is not saved, it is DETECTED from the roads on
    # every build and on every scene load -- so a player that could not find them
    # would load a track whose crossings were holes.
    src/RoadJunction.cpp
    # Decals on the carriageway. Runtime, like the side objects: the scene
    # file holds the rules and the patches are lofted from them on load, so
    # the shipped player has to be able to build them too.
    src/RoadDecal.cpp
    src/RaceSim.cpp
    src/Difficulty.cpp
    src/RaceGrid.cpp
    # The scene's cameras. Runtime, like everything a saved scene contains: a
    # follow camera is scene data, and the shipped player has to resolve it too.
    src/CameraSystem.cpp
    # The multishot camera: the shot director the Camera component's Multishot
    # mode runs on. Runtime for the same reason as the cameras themselves -- a
    # shot list is scene data, and an attract screen or a replay in the shipped
    # player is exactly where it earns its keep.
    src/MultiShot.cpp
    # The post chain (SSAO, bloom, tonemap, speed blur, FXAA). Runtime: the
    # shipped player draws the same frame the editor does.
    src/PostChain.cpp
    # Liquid on the camera lens (game.lensSplash). Runtime: a game's effect.
    src/LensDrops.cpp
    # Water running down panes of glass (Glass drops component).
    src/GlassDrops.cpp
    # Volumetric fog (the marched mist volume, not lit.frag's height haze).
    # Runtime: a fog bank is part of the world the scene author built, so the
    # shipped player has to march it too.
    src/VolumetricFog.cpp
    src/FogNoise.cpp
    # The in-game graphics menu. Runtime by definition: fitting the game to
    # the machine is the shipped player's job, not the editor's.
    src/GraphicsMenu.cpp
    src/RaceHud.cpp
    src/Showroom.cpp
    src/RoadSide.cpp
    # Fences, walls, railway track and bridges along a spline. Runtime, not
    # editor-only: a run is derived from its path + rule on load, so the shipped
    # player has to be able to build it too -- the scene file holds the rule,
    # not the geometry.
    src/SplineGen.cpp
    src/BridgeGen.cpp
    src/SplineSystem.cpp
    # A tram line: the track in the street (TramGen) and the trams on it --
    # their simulation (TramSim, pure), their drawing (TramSystem) and the
    # town's people riding them (TramRiders, pure).
    src/TramGen.cpp
    src/TramSim.cpp
    src/TramSystem.cpp
    src/TramCar.cpp
    src/TramRiders.cpp
    # Brooks, rivers and canals. Runtime, and more so than the fences: a
    # watercourse CUTS THE TERRAIN, so the shipped player has to re-derive the
    # bed on load or the ground the scene was authored against is not the ground
    # it is played on. The file holds the path and the rule, never the channel.
    src/RiverGen.cpp
    src/RiverSystem.cpp
    # The tower generator and the roadside city are RUNTIME, not editor-only: a
    # district is derived from its biome rules on load, so the shipped player has
    # to be able to build it too -- the scene file holds the rules, not the towers.
    src/BuildingGen.cpp
    # Registers the House component: a scene holding a generated house has to
    # load in the player without losing it, even though only the editor builds one.
    src/HouseGen.cpp
    # Registers the Stair component, for the same reason.
    src/StairGen.cpp
    src/CityGen.cpp
    # Whole towns (streets, blocks, buildings). Runtime for the same reason as
    # the roadside city: the scene holds the rule, the player derives the town.
    src/CityPlan.cpp
    src/CivicGen.cpp
    # The small things of a street: signs, bins, adverts, manholes, house numbers.
    src/StreetProps.cpp
    src/CitySystem.cpp
    # The city game: a real place's towns taken over as a town to run -- the
    # simulation, the buildings and sites in the world, the HUD and tools.
    src/CityGame.cpp
    src/CityGameScene.cpp
    src/CityGameUi.cpp
    # The towns as somewhere to go: named places and a way on foot over the
    # pavements (game.townPlaces / townPath / streetAt).
    src/TownNav.cpp
    # Street-name signs: the town letters its crossings, and a placed sign keeps
    # its parameters on the root (StreetSignComponent), which the player must load.
    src/StreetSign.cpp
    # Outlines filled with triangles (or trapezoids): the signs' letters, a card's.
    src/PolyFill.cpp
    # QR codes: a placed one keeps its parameters on the root (QrCodeComponent),
    # which the player must load.
    src/QrEncode.cpp
    src/QrCode.cpp
    # Cards (text and a code on a plate) keep their parameters on the root
    # (CardComponent) too; the lettering reads fonts through its own stb_truetype.
    src/Lettering.cpp
    src/CardGen.cpp
    # Closed solids for printing without booleans (SolidBuild.hpp), and what is
    # made of them: Gridfinity bins and baseplates, cable holders, pen holders,
    # spider webs, winter stencils -- each keeps its parameters on its root
    # (GridfinityComponent, CableHolderComponent, PenHolderComponent,
    # SpiderWebComponent, WinterStencilComponent).
    src/SolidBuild.cpp
    src/Gridfinity.cpp
    src/CableHolder.cpp
    src/PenHolder.cpp
    src/SpiderWeb.cpp
    src/WinterStencil.cpp
    src/TerrainModel.cpp
    # Parametric designs (CadDesign.hpp): expressions with units, sketches and
    # their constraint solver, distance-field solids and their mesher. A placed
    # part keeps its design on its root (CadComponent), which the player must load.
    src/CadExpr.cpp
    src/CadSketch.cpp
    src/CadSdf.cpp
    src/CadMesh.cpp
    src/CadDesign.cpp
    # The towns' traffic: the simulation (runtime, the player drives it too) and
    # its drawing.
    src/TrafficSim.cpp
    src/TownTraffic.cpp
    # ...and the street lamps the towns stand along their pavements.
    src/TownLamps.cpp
    src/HalfResSky.cpp
    src/RainRenderer.cpp
    # Weather presets: the named skies a project keeps in weather.json.
    # Runtime, not editor-only -- a loaded scene names the preset it is on, and
    # applying a weather is a thing the shipped game may want to do (a script
    # switching to Storm for a lap) without a panel in the room. Only the panel
    # that edits one is editor-only, below.
    src/WeatherPreset.cpp
    # The sky as a stack of layers: the ordering and the uniform upload. Runtime
    # for the same reason WeatherPreset is -- the shipped player draws the sky.
    # (The panel that edits the layers is in here too, behind the same ImGui
    # guard every other editor panel uses.)
    src/SkyLayers.cpp
    src/SpraySystem.cpp
    src/ParticleSystem.cpp
    # Rocket exhaust: the puff simulation and the volume it is drawn as.
    src/ExhaustSim.cpp
    src/ExhaustFx.cpp
    src/SkidSystem.cpp
    # Soft bodies (Jolt SoftBody): jelly, balloons, cloth. Runtime, like the rest
    # of the physics -- a wobbling object is scene data, and the shipped player
    # has to simulate and draw it too.
    src/SoftBodySystem.cpp
    src/TrailSystem.cpp
    # Lock-on missiles: gameplay, so the shipped player needs it too (the
    # settings panel inside it is simply never called there).
    src/WeaponSystem.cpp
    src/WorldAudio.cpp
    src/CarAudio.cpp
    src/GliderAudio.cpp
    src/UiOverlay.cpp
    src/UiStyle.cpp
    src/VideoLibrary.cpp
    src/CameraTexture.cpp
    src/LimbIK.cpp
    src/SpringBones.cpp
    src/BonePush.cpp
    src/Decals.cpp
    src/Swing.cpp
    src/Platforms.cpp
    # Sails and flags the wind moves: posed from where each piece is tied, the
    # model's mesh swapped for a posable one for the length of Play.
    src/SailCloth.cpp src/Sails.cpp
    src/Shatter.cpp
    src/Sever.cpp
    # Profiler + its window are runtime, not editor-only: measuring the shipped
    # player is the case that matters most, and the editor's own panels are
    # exactly the overhead you want excluded when you do.
    src/Profiler.cpp
    src/GpuTimer.cpp
    # Loading a baked light grid and lighting from it. Runtime by definition:
    # it is what the shipped game does with the editor's bake.
    # What is selected, and the invariant tying the active object to the
    # set. Shared with the player: ProjectIO clears the selection on load.
    src/Selection.cpp
    # Keyframe animation over inspector properties. Runtime, not editor-only:
    # the shipped player plays a scene's clip, the same way it plays its
    # opening camera move.
    src/AnimSystem.cpp
    # The animation state machine: which clip an object plays and what moves it
    # to the next. Runtime, like the clips it names -- the shipped player runs
    # the graph, the editor only draws it.
    src/AnimGraph.cpp
    # Behaviour graphs: what an object does, drawn and compiled to Lua at Play.
    # Runtime, because the shipped player compiles and runs them too.
    src/Behaviour.cpp
    # The open water: the spectral sea, the waves things make on it, drawn.
    src/Ocean.cpp
    src/WaveSim.cpp
    src/OceanRenderer.cpp
    src/ShoreMap.cpp
    src/SeaSpray.cpp
    # The sequencer's model and its runner: shots, animation strips and audio
    # regions on one clock. Runtime -- the shipped player runs a cutscene.
    src/Sequencer.cpp
    src/LightGrid.cpp
    src/DebugOverlay.cpp)

# Editor-only sources: panels, tools and dialogs reachable only from the editor
# UI. Compiled into `sandbox` but not `player`. (TerrainPanel.hpp stays included
# by both -- the runtime render uses its TerrainLook/TerrainLayer structs -- but
# TerrainPanel.cpp, the panel widget, is editor-only.)
set(SANDBOX_EDITOR_SOURCES
    # The Shader Editor: custom shaders as GLSL (with completion and live
    # errors) or as node graphs, with the renderer's own preview.
    src/ShaderEditor.cpp src/ShaderGraphCanvas.cpp src/ShaderParamsUi.cpp
    src/ShaderPreview.cpp src/GlslLanguage.cpp src/ShaderGraphExamples.cpp
    # Crash recovery: the periodic scene snapshot and the dialog that offers it
    # back. Editor-only -- the player has no unsaved work to lose.
    src/Autosave.cpp
    src/GridRenderer.cpp
    # Standard views + middle-mouse pan for the editor viewport. Editor-only:
    # the player has a game to look at, not a viewport to navigate.
    src/ViewportNav.cpp
    # The keyframe timeline. Editor-only: the player has an animation to run,
    # not one to author.
    src/TimelinePanel.cpp
    # The sequencer, drawn. Editor-only: the player runs a sequence, it does not
    # edit one.
    src/SequencerPanel.cpp
    # The animation state machine, drawn. Editor-only: the player runs a graph,
    # it does not draw one.
    src/GraphPanel.cpp
    src/BehaviourPanel.cpp
    src/FadeTimeline.cpp
    # Prefabs as .zip packages between projects. Editor-only: the zip code
    # (miniz, via tinyexr_dep) is linked into the editor alone.
    src/PrefabPackage.cpp
    # The selection as a 3MF for a 3D printer, and its dialog. Editor-only, and
    # zipped with the same miniz.
    src/Export3mf.cpp src/Export3mfWrite.cpp
    src/Export3mfDialog.cpp
    src/ExportUsd.cpp src/ExportUsdDialog.cpp
    src/MeshPaint.cpp
    # The scene tree and the selected entity's fields -- the editor's two
    # always-open panels. Editor-only: the player has no scene to edit.
    src/HierarchyPanel.cpp
    src/InspectorPanel.cpp
    # The Modifiers component's card in the Inspector.
    src/ModifierPanel.cpp
    # The Procedural window (node graph editor) and its ready-made graphs --
    # and where the textures its graphs paint become library materials.
    src/ProcGraphPanel.cpp
    src/ProcGraphBakes.cpp
    src/ProcPresets.cpp
    src/MaterialsPanel.cpp
    # The Materials panel's preview ball (matpreview shaders).
    src/MaterialPreview.cpp
    # The audio mixer's desk. Editor-only, like every other panel --
    # the desk's STATE is a header (MixerPanel.hpp) the player compiles
    # too, because the gains are read in the frame loop either way.
    src/MixerPanel.cpp
    # The Log window over fitzel::logcap (stdout/stderr capture).
    src/LogPanel.cpp
    src/MeshPaintPanel.cpp
    src/ModelingKeys.cpp
    src/ModelingPanel.cpp
    src/ModelingSweep.cpp
    # Vertex/edge/face selection, the viewport overlay and the floating toolbar.
    src/ModelingTools.cpp
    # Building and hearing a synth patch. The patches themselves are runtime
    # (fitzel::synth) -- a shipped game plays them, it just cannot edit them.
    src/SynthPanel.cpp
    # The song sequencer: arrangement, piano roll, transport. The songs and
    # their engine are runtime (fitzel::song) -- the panel only makes them.
    src/SongPanel.cpp
    src/SongPianoRoll.cpp
    # The video sequencer: a film cut from recordings, pictures, titles and
    # songs, previewed and exported through the machine's ffmpeg. Editor-only:
    # the game plays what it exports (.fvid), never a film.
    src/VideoSeq.cpp
    src/VideoSeqMedia.cpp
    src/VideoSeqRender.cpp
    src/VideoSeqPanel.cpp
    src/VideoSeqTimeline.cpp
    # Help -> Lua API / Strahl Reference: docs/lua-scripting.md and
    # docs/strahl.md, read and searched in the editor.
    src/DocPanel.cpp
    # File > Test in Browser: starts webplayer (tools/webplayer.cpp) on the web
    # export and talks to it over its stdin/stdout.
    src/WebTest.cpp
    # Taken out of main.cpp: the menu bar, the toolbar strip's icons, the Lua
    # editor's completion + script templates, and the Assets browser's
    # thumbnail disk cache.
    src/EditorMenus.cpp
    src/ToolbarIcons.cpp
    # Every tool window's picture, in front of its name wherever it is listed.
    src/WindowIcons.cpp
    src/LuaCompletion.cpp
    src/ThumbCache.cpp
    # The screen as Blender-style areas: split, join, an editor menu per area
    # (the tree on its own, then its headers, dividers and docking).
    src/AreaTree.cpp
    src/Areas.cpp
    # The strip across the top of every 3D view: its shading and viewpoint.
    src/ViewBar.cpp
    # The Lua script editor window (its buffer, completion, New Script dialog).
    src/ScriptEditor.cpp
    # A project's C# side: the Visual Studio solution, the background build,
    # the "C# Scripts" window (CSharpProject.hpp).
    src/CSharpProject.cpp
    # The C# editor: its text widget (a fork of ImGuiColorTextEdit), the window
    # with completion, hover, problems..., and the line to its language service
    # (Fitzel.LanguageServer, below).
    src/CodeEditor.cpp
    src/CSharpEditor.cpp
    src/CSharpLanguage.cpp
    # A language model's help (Ollama): its client, the editors' suggestions
    # and Ctrl+I, and the Assistant window that works the editor through tools.
    src/Ollama.cpp
    src/CodeAssist.cpp
    src/AssistantTools.cpp
    src/AssistantPanel.cpp
    # The road tool's viewport handles and the point list's bookkeeping.
    src/RoadEdit.cpp
    # The Sky & atmosphere and Colour grade panels (their settings: PostLook.hpp).
    src/LookPanels.cpp
    # The editor's core as the tools outside main() see it, the viewport as
    # they take it, and the first of them: an asset dropped on the scene.
    src/EditorContext.cpp
    src/ViewportFrame.cpp
    src/SceneDrop.cpp
    # What the grass/tree/flower/scatter brushes and texture paint share: the
    # aim at the ground, the throttled drag, the ring.
    src/GroundBrush.cpp
    # The marks drawn over the scene image: the 3D cursor, the selection's
    # boxes and component gizmos, the icons of the lights, cameras, sounds and
    # empties -- and the pictures those icons are.
    src/ViewportOverlay.cpp
    src/ObjectIcons.cpp
    # Selecting in the viewport: click, Ctrl+click, Ctrl+drag box, click-to-place.
    src/ViewportPick.cpp
    # The transform gizmo, on the selected object or on the face being modelled.
    src/TransformGizmo.cpp
    # The 3D cursor: Shift+Right-click, the Shift+S snap menu, its panel.
    src/Cursor3D.cpp
    # The modelling mode's host side: edits as undo steps, the modal edits of
    # its keys, the viewport while it is on, and its Modeling and UV panels.
    src/ModelMode.cpp
    src/ModelModePanels.cpp
    # The Scene window's corner read-outs: the camera preview, what Play starts
    # as, the tracer's status, the way out of a camera view, the view's name.
    src/ViewportHud.cpp
    # Delete, duplicate, unpack, main camera and the hierarchy menu's "add ...".
    src/SceneOps.cpp
    # The Assets browser and the Unity asset importer's panel.
    src/AssetsPanel.cpp
    src/UnityImportPanel.cpp
    # The Stats and Camera windows.
    src/ViewPanels.cpp
    # The toolbar strip under the menu bar.
    src/Toolbar.cpp
    # The UI overlay panel: its undo bracket and "Copy to scene".
    src/UiOverlayPanel.cpp
    # Picture buttons (a floppy for save, a sine for sine...): the words go in
    # the tooltip, the shape is what you aim at.
    src/Pictogram.cpp
    src/UvPanel.cpp
    src/ModelsPanel.cpp
    src/PrefabsPanel.cpp
    # Editing a prefab away from the scene: a mode, and therefore editor-only.
    src/PrefabEdit.cpp
    src/AssetDrop.cpp
    src/VideoImport.cpp
    # The level generator: the pure core that lays a whole race scene out from
    # one seed, and its panel. Editor-only -- a generated circuit is saved as an
    # ordinary scene, so the shipped player has nothing to generate.
    src/LevelGen.cpp
    src/LevelPanel.cpp
    # The world generator: plans a whole landscape (land, water, towns, roads,
    # farms, rock) so every other generator gets its part of the same place.
    # Editor-only for the same reason as the level generator.
    src/WorldGen.cpp
    src/WorldGenPanel.cpp
    # ...and its real places: a square of a real map, read and decided on
    # (GeoPlan), fetched through the local cache server fitzelgeo (GeoClient).
    src/GeoPlan.cpp
    src/GeoTiles.cpp
    src/GeoNet.cpp
    src/GeoClient.cpp
    src/SunPlaceUi.cpp
    src/RoadPanel.cpp
    src/SplinePanel.cpp
    src/BridgePanel.cpp
    src/SplineEdit.cpp
    src/RiverPanel.cpp
    src/RiverEdit.cpp
    src/WeatherPanel.cpp
    src/NaturePanel.cpp
    src/SkyLayersPanel.cpp
    src/TerrainPanel.cpp
    src/SculptPanel.cpp
    src/PaintPanel.cpp
    src/FolderDialog.cpp
    src/GameSettingsPanel.cpp
    # Shipping: the game's icon (a PNG scaled into the exe's resources) and the
    # setup that wraps a finished export. Editor-only -- the player has no
    # export menu, and neither the image resizer nor the PE resource writer
    # would ever run inside a shipped game.
    src/IconEmbed.cpp
    src/InstallerBuild.cpp
    # The web export's size budget: oversized pictures and sounds re-encoded smaller.
    src/WebBudget.cpp
    src/ScatterTool.cpp
    # Stamping prefabs along a road. Editor-only: it turns a road + a rule into
    # ordinary entities once, and the shipped player only ever loads the result.
    src/RoadPrefab.cpp
    # ...and objects along a spline path, the same way (see SplinePlace.hpp).
    src/SplinePlace.cpp
    src/BuildingPanel.cpp
    src/HousePanel.cpp
    src/StairPanel.cpp
    src/AddMenu.cpp
    src/WaveDoc.cpp
    src/WaveEditPanel.cpp
    src/StreetSignPanel.cpp
    src/QrCodePanel.cpp
    src/CardPanel.cpp
    src/GridfinityPanel.cpp
    src/CableHolderPanel.cpp
    src/PenHolderPanel.cpp
    src/SpiderWebPanel.cpp
    src/WinterStencilPanel.cpp
    src/TerrainModelPanel.cpp
    src/CadPanel.cpp
    src/CadSketchView.cpp
    src/CadIcons.cpp
    src/TreeGen.cpp
    src/TreeGlb.cpp
    src/TreePreview.cpp
    src/TreeGenPanel.cpp
    # Retargeting: motions of other skeletons onto a character (Retarget.hpp),
    # FBX/BVH/.blend read through an installed Blender (Blender.hpp).
    src/Retarget.cpp
    src/RetargetRig.cpp
    src/RetargetGlb.cpp
    src/RetargetPreview.cpp
    src/RetargetPanel.cpp
    src/RigGlb.cpp
    src/Blender.cpp
    # Hold Pose Studio: first-person arms put on a weapon by hand (HoldPose.hpp)
    src/HoldPose.cpp
    src/HoldPosePanel.cpp
    # The Image editor: a small Photoshop for textures (ImageDoc.hpp is the
    # picture, layers and undo; ImageOps.cpp the tools; ImageEditPanel the window).
    src/ImageDoc.cpp
    src/ImageOps.cpp
    src/ImageFx.cpp
    src/ImagePsd.cpp
    src/ImageAvif.cpp
    # ...and Image > Trace to SVG: the outlines of a picture as a drawing.
    src/ImageTrace.cpp
    # ...and Image > Upscale (AI): Real-ESRGAN's networks in compute shaders
    # (Upscale), their weights read without Python (ModelWeights), the work
    # around them (UpscaleJob) and the dialog (ImageUpscale).
    src/ModelWeights.cpp
    src/Upscale.cpp
    src/UpscaleJob.cpp
    src/ImageUpscale.cpp
    src/ImageEditPanel.cpp
    src/ImageCanvas.cpp
    src/ImageIcons.cpp
    # ...and its "New image from prompt": the window, and the line to ComfyUI.
    src/ImagePrompt.cpp
    src/ComfyUi.cpp
    # ...and "Build material from layers": the maps (ImageMaterial) and the
    # library material they become (MaterialBuild).
    src/ImageMaterial.cpp
    src/MaterialBuild.cpp
    src/CityPanel.cpp
    src/CityPlanPanel.cpp
    # The offline path tracer: the still-image renderer behind the Render panel.
    # Editor-only, all three files. A shipped game has no use for a renderer that
    # takes minutes a frame, and the tracer's whole point is the picture you make
    # OF the game rather than one you play in.
    src/PathTrace.cpp
    src/PathTraceCapture.cpp
    src/PathTracePanel.cpp
    # Exact shapes, CSG and the per-ray function VM the tracer gained for scene
    # scripts (TraceShapes.hpp, TraceFunc.hpp).
    src/TraceFunc.cpp
    src/TraceShapes.cpp
    src/TraceMesh.cpp
    # Strahl, the tracer's scene language, and its window (StrahlPanel.hpp).
    src/StrahlParse.cpp
    src/StrahlEval.cpp
    src/StrahlCompile.cpp
    src/StrahlScene.cpp
    src/StrahlComplete.cpp
    src/StrahlPrelude.cpp
    src/StrahlPrint.cpp
    # POV-Ray scenes into Strahl (PovImport.hpp).
    src/PovParse.cpp
    src/PovEmit.cpp
    src/PovQuery.cpp
    src/StrahlPanel.cpp
    # Everything the viewport draws that the render queue does not carry --
    # forest, flowers, water, far terrain, wildlife, particles, rain, clouds,
    # sky -- rebuilt for the tracer from the systems' own data.
    src/WorldTrace.cpp
    # The same tracer on the GPU. Editor-only like the rest of it -- and unlike
    # the rest of it, optional at RUNTIME too: a context below 4.3 has no
    # compute shaders and the machine renders on the CPU (see gputrace::available).
    src/GpuTrace.cpp
    # The same tracer, left running in the viewport (the Pathtraced shading
    # mode). Editor-only for the same reason as the three above it.
    src/ViewportTrace.cpp
    # Filling a light grid needs the whole path tracer; sampling one needs a
    # texture lookup. Only the BAKE is editor-only -- LightGrid.cpp itself is
    # runtime, below, so a shipped game lights from a bake without linking a
    # line of the renderer that made it.
    src/LightGridBake.cpp
    src/VehicleGizmo.cpp
    src/VehicleTool.cpp
    src/GliderTool.cpp
    # `--shots <file>`: a list of fixed views photographed in one Play run.
    # Editor-only, like --profile-shot -- it is a look-development tool.
    src/ShotList.cpp
    # The game recorder: a Play run kept frame by frame, replayed over the
    # scene, rendered to MP4 (ffmpeg) or MJPEG AVI (built in). Editor-only --
    # recording is a look at the game, not part of it.
    src/GameRecorder.cpp
    src/RecorderSession.cpp
    src/RecorderPanel.cpp
    src/VideoWriter.cpp)

# The browser build (web/build-web.bat): only the player, as player.js +
# player.wasm. No editor -- nothing of it would run in a page -- and none of the
# check harnesses below, which are desktop programs that open their own windows.
# The game itself (assets, project, content) is not baked in: the page fetches
# the exported game.fpak and mounts it before main() runs (web/index.html), so
# one compiled player serves every game, as player.exe does on the desktop.
if(EMSCRIPTEN)
    add_executable(player ${SANDBOX_RUNTIME_SOURCES})
    target_compile_definitions(player PRIVATE FITZEL_PLAYER
        # Relative on purpose: in the browser the game is mounted at the root of
        # the virtual file system, and the build machine's paths mean nothing.
        FITZEL_CONTENT_DIR="content"
        FITZEL_TEXTURE_DIR="content/textures"
        FITZEL_SOUND_DIR="content/sounds"
        FITZEL_MODEL_DIR="content/models")
    # stb: only its include directory, for Lettering.cpp's private stb_truetype.
    target_link_libraries(player PRIVATE fitzel lua_dep nlohmann_json::nlohmann_json stb_headers)
    target_link_options(player PRIVATE
        # Threads: the terrain/scatter/tree streaming pools, Jolt's job system,
        # model texture decoding and the audio device all run on workers. A pool
        # made up front, because a worker started on demand only comes up once
        # the main thread returns to the browser -- and a thread the main thread
        # waits for (Model.cpp's parallel decode joins its workers) would never
        # start. Past the pool it grows, so a miscount is a stall, not a hang.
        "-sPTHREAD_POOL_SIZE=24"
        "-sDEFAULT_PTHREAD_STACK_SIZE=2MB"
        # main() keeps every system as a local; its frame alone is far past the
        # 64 KB default stack.
        "-sSTACK_SIZE=16MB"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sINITIAL_MEMORY=512MB"
        "-sMAXIMUM_MEMORY=4GB"
        "-sFORCE_FILESYSTEM=1"
        # Saves outlive the tab in the browser's IndexedDB (web/index.html).
        "-lidbfs.js"
        "-sEXPORTED_RUNTIME_METHODS=FS,ENV,IDBFS,callMain,addRunDependency,removeRunDependency,HEAPF32,HEAP32,HEAPU8"
        # miniaudio's Web Audio glue calls this one through Module (the device
        # resuming after the first click); without it the page stays silent.
        "-sEXPORTED_FUNCTIONS=_main,_ma_device__on_notification_unlocked"
        "-sENVIRONMENT=web,worker"
        # The page decides when main() runs: after game.fpak has arrived.
        "-sINVOKE_RUN=0"
        "-sEXIT_RUNTIME=0"
        # C# scripts: the engine's half of the way to the .NET runtime the
        # page starts beside it (CSharpHost.cpp, sandbox/dotnet/Fitzel.Web).
        "--js-library=${CMAKE_SOURCE_DIR}/web/fitzel-dotnet.js"
        $<$<CONFIG:Debug>:-sASSERTIONS=2>
        $<$<NOT:$<CONFIG:Debug>>:-sASSERTIONS=1>)
    set_target_properties(player PROPERTIES SUFFIX ".js"
        LINK_DEPENDS ${CMAKE_SOURCE_DIR}/web/fitzel-dotnet.js)
    return()
endif()

# The editor: full sandbox with all panels/tools.
# main.cpp is past MSVC's default 65k sections per object file (every lambda
# handed to a std::function is a few of them). /bigobj lifts the limit and costs
# nothing at run time; it is not a licence to keep growing the file -- see the
# note on keeping main small.
if(MSVC)
    set_source_files_properties(src/main.cpp PROPERTIES COMPILE_OPTIONS /bigobj)
endif()
add_executable(sandbox ${SANDBOX_RUNTIME_SOURCES} ${SANDBOX_EDITOR_SOURCES})

# The Render panel writes the finished image out: stb_image_write for the PNG,
# tinyexr for the linear .exr beside it. Both are header-only interfaces whose
# implementation TUs live in the engine (tinyexr) or in PathTracePanel.cpp (stb
# write); this only puts their include directories on the editor, and the player
# gets neither.
target_link_libraries(sandbox PRIVATE stb_headers tinyexr_dep cgltf_dep) # cgltf: Retarget*.cpp
# AVIF in the Image editor (ImageAvif.cpp): libavif + libaom, or nothing
# (cmake/Dependencies.cmake). Editor only, like the rest of the Image editor.
target_link_libraries(sandbox PRIVATE fitzel_avif)

# The player: the same runtime compiled with FITZEL_PLAYER, which #ifndef's out
# the editor UI in main.cpp. This is the binary shipped by "Export Game". It
# gets stb's include directory after all, for the one runtime source that
# compiles its own (static) copy of a stb library: Lettering.cpp.
add_executable(player ${SANDBOX_RUNTIME_SOURCES})
target_compile_definitions(player PRIVATE FITZEL_PLAYER)
target_link_libraries(player PRIVATE stb_headers)

foreach(tgt sandbox player)
    target_link_libraries(${tgt} PRIVATE fitzel lua_dep nlohmann_json::nlohmann_json)
    if(WIN32)
        target_link_libraries(${tgt} PRIVATE ws2_32)   # net.* (NetSocket.cpp)
    endif()

    # Inject the path to the project's content root (textures, models, sounds) at
    # the repo root, so the app can load the large, git-ignored assets without
    # copying ~250 MB into the build dir. The AssetDatabase scans this tree.
    target_compile_definitions(${tgt} PRIVATE
        FITZEL_CONTENT_DIR="${CMAKE_SOURCE_DIR}/content"
        FITZEL_TEXTURE_DIR="${CMAKE_SOURCE_DIR}/content/textures"
        FITZEL_SOUND_DIR="${CMAKE_SOURCE_DIR}/content/sounds"
        FITZEL_MODEL_DIR="${CMAKE_SOURCE_DIR}/content/models")

    # Release on Windows: link as a GUI app so starting the exe doesn't put a
    # console window behind it. /ENTRY keeps plain main() as the entry point --
    # /SUBSYSTEM:WINDOWS would otherwise demand a WinMain. Debug keeps its
    # console: that's the build you attach a debugger to and watch logs in.
    # main() re-adopts the parent console when there is one (FITZEL_WINDOWED),
    # so running it FROM a terminal still prints.
    if(MSVC)
        target_compile_definitions(${tgt} PRIVATE $<$<CONFIG:Release>:FITZEL_WINDOWED>)
        target_link_options(${tgt} PRIVATE
            $<$<CONFIG:Release>:/SUBSYSTEM:WINDOWS>
            $<$<CONFIG:Release>:/ENTRY:mainCRTStartup>)
    endif()

endforeach()

# raum's stage (RaumStage.hpp): raum's own Wayland protocol, spoken on GLFW's
# connection. The XML is a copy of raum's (raum/protocols); raum is the one
# that defines it. Without wayland-client and wayland-scanner the stage is
# built without it and simply never connects.
if(UNIX AND NOT APPLE)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(FITZEL_WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
        pkg_get_variable(FITZEL_WAYLAND_SCANNER wayland-scanner wayland_scanner)
    endif()
    if(FITZEL_WAYLAND_CLIENT_FOUND AND FITZEL_WAYLAND_SCANNER)
        set(RAUM_STAGE_XML ${CMAKE_CURRENT_SOURCE_DIR}/protocols/raum-stage-v1.xml)
        set(RAUM_STAGE_DIR ${CMAKE_CURRENT_BINARY_DIR}/protocols)
        file(MAKE_DIRECTORY ${RAUM_STAGE_DIR})
        add_custom_command(OUTPUT ${RAUM_STAGE_DIR}/raum-stage-v1-client-protocol.h
            COMMAND ${FITZEL_WAYLAND_SCANNER} client-header ${RAUM_STAGE_XML}
                    ${RAUM_STAGE_DIR}/raum-stage-v1-client-protocol.h
            DEPENDS ${RAUM_STAGE_XML} VERBATIM)
        add_custom_command(OUTPUT ${RAUM_STAGE_DIR}/raum-stage-v1-protocol.c
            COMMAND ${FITZEL_WAYLAND_SCANNER} private-code ${RAUM_STAGE_XML}
                    ${RAUM_STAGE_DIR}/raum-stage-v1-protocol.c
            DEPENDS ${RAUM_STAGE_XML} VERBATIM)
        add_library(raum_stage_protocol STATIC
            ${RAUM_STAGE_DIR}/raum-stage-v1-client-protocol.h
            ${RAUM_STAGE_DIR}/raum-stage-v1-protocol.c)
        target_include_directories(raum_stage_protocol PUBLIC ${RAUM_STAGE_DIR})
        target_link_libraries(raum_stage_protocol PUBLIC PkgConfig::FITZEL_WAYLAND_CLIENT)
        foreach(tgt sandbox player)
            target_link_libraries(${tgt} PRIVATE raum_stage_protocol)
            target_compile_definitions(${tgt} PRIVATE FITZEL_RAUM_STAGE=1)
        endforeach()
    endif()
endif()

# Fitzel.dll -- the C# half of the script API (sandbox/dotnet/Fitzel) -- next to
# the executables in bin/dotnet/, where CSharpHost starts .NET from. Built with
# the .NET SDK's `dotnet build`; without the SDK the editor still builds and C#
# scripts report that Fitzel.dll is missing. The intermediate files go into the
# build tree (--artifacts-path), not beside the sources.
if(NOT EMSCRIPTEN)
    find_program(FITZEL_DOTNET_EXE dotnet)
    if(FITZEL_DOTNET_EXE)
        file(GLOB_RECURSE FITZEL_DOTNET_SOURCES CONFIGURE_DEPENDS
             ${CMAKE_CURRENT_SOURCE_DIR}/dotnet/Fitzel/*.cs
             ${CMAKE_CURRENT_SOURCE_DIR}/dotnet/Fitzel/*.csproj
             ${CMAKE_CURRENT_SOURCE_DIR}/dotnet/Fitzel.LanguageServer/*.cs
             ${CMAKE_CURRENT_SOURCE_DIR}/dotnet/Fitzel.LanguageServer/*.csproj)
        set(FITZEL_DOTNET_STAMP ${CMAKE_CURRENT_BINARY_DIR}/dotnet.stamp)
        add_custom_command(OUTPUT ${FITZEL_DOTNET_STAMP}
            COMMAND ${CMAKE_COMMAND} -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1
                    ${FITZEL_DOTNET_EXE} build ${CMAKE_CURRENT_SOURCE_DIR}/dotnet/Fitzel/Fitzel.csproj
                    -c Release -nologo -v:q -tl:off
                    -o $<TARGET_FILE_DIR:sandbox>/dotnet
                    --artifacts-path ${CMAKE_CURRENT_BINARY_DIR}/dotnet-artifacts
            # The C# editor's language service (Roslyn from the SDK; CSharpLanguage.hpp).
            COMMAND ${CMAKE_COMMAND} -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1
                    ${FITZEL_DOTNET_EXE} build ${CMAKE_CURRENT_SOURCE_DIR}/dotnet/Fitzel.LanguageServer/Fitzel.LanguageServer.csproj
                    -c Release -nologo -v:q -tl:off
                    -o $<TARGET_FILE_DIR:sandbox>/dotnet
                    --artifacts-path ${CMAKE_CURRENT_BINARY_DIR}/dotnet-artifacts
            COMMAND ${CMAKE_COMMAND} -E touch ${FITZEL_DOTNET_STAMP}
            DEPENDS ${FITZEL_DOTNET_SOURCES}
            COMMENT "Building Fitzel.dll (C# script API) and the C# language service")
        add_custom_target(sandbox_dotnet ALL DEPENDS ${FITZEL_DOTNET_STAMP})
        add_dependencies(sandbox sandbox_dotnet)
        add_dependencies(player  sandbox_dotnet)

        # csharpcheck (sandbox/tools/csharpcheck.cpp): the C# backend end to end --
        # make a project, `dotnet build` it, host .NET, run scripts against real
        # entities (fields, transform, spawn, input, HUD, exceptions, OnDestroy,
        # rebuild + reload, compile errors). Exit code 0 = all passed.
        #   build/release/bin/csharpcheck.exe [project dir]    (build/linux/bin/csharpcheck)
        add_executable(csharpcheck tools/csharpcheck.cpp
                       src/CSharpHost.cpp src/CSharpProject.cpp src/GameSettings.cpp
                       src/ScriptSystem.cpp src/SaveData.cpp src/SynthSystem.cpp src/SongSystem.cpp
                       src/ScriptNet.cpp src/NetRelay.cpp src/NetSocket.cpp src/ScriptLlm.cpp
                       src/Component.cpp src/PropertyMeta.cpp src/Primitives.cpp
                       src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                       src/MultiShot.cpp src/SandboxMath.cpp)
        target_include_directories(csharpcheck PRIVATE src)
        target_compile_definitions(csharpcheck PRIVATE FITZEL_PLAYER)
        target_link_libraries(csharpcheck PRIVATE fitzel imgui lua_dep glm::glm nlohmann_json::nlohmann_json)
        add_dependencies(csharpcheck sandbox_dotnet)

        # cseditorcheck (sandbox/tools/cseditorcheck.cpp): the C# editor window
        # driven by key events against the real language service -- typing help,
        # completion, signature help, squiggles, hover, F12, comments, format.
        #   cd build/release/bin && cseditorcheck.exe <C# project dir> [outDir]
        add_executable(cseditorcheck tools/cseditorcheck.cpp
                       src/CSharpEditor.cpp src/CodeEditor.cpp src/CSharpLanguage.cpp
                       src/CodeAssist.cpp src/Ollama.cpp
                       src/CSharpHost.cpp src/CSharpProject.cpp
                       src/ScriptSystem.cpp src/SaveData.cpp src/SynthSystem.cpp src/SongSystem.cpp
                       src/ScriptNet.cpp src/NetRelay.cpp src/NetSocket.cpp src/ScriptLlm.cpp
                       src/Component.cpp src/PropertyMeta.cpp src/Primitives.cpp
                       src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                       src/MultiShot.cpp src/SandboxMath.cpp)
        target_include_directories(cseditorcheck PRIVATE src)
        target_compile_definitions(cseditorcheck PRIVATE FITZEL_PLAYER)
        target_link_libraries(cseditorcheck PRIVATE fitzel imgui lua_dep glm::glm nlohmann_json::nlohmann_json
                              stb_headers)
        if(WIN32)
            target_link_libraries(csharpcheck   PRIVATE ws2_32)
            target_link_libraries(cseditorcheck PRIVATE ws2_32 shell32 dbghelp)
        endif()
        add_dependencies(cseditorcheck sandbox_dotnet)
    else()
        message(STATUS "dotnet not found -- Fitzel.dll is not built; C# scripts will "
                       "not run. Install the .NET 10 SDK and re-run CMake.")
    endif()
endif()

# The shader check (sandbox/tools/shadercheck.cpp): compiles every shader in
# assets/shaders against a real GL context and exits non-zero if the driver
# rejects one. A console program on purpose -- the editor is /SUBSYSTEM:WINDOWS
# in Release and has nowhere to print a compile error to, which is exactly how a
# broken shader ends up silently doing nothing. Run it after editing a shader:
#   build\release\bin\shadercheck.exe sandbox\assets\shaders
add_executable(shadercheck tools/shadercheck.cpp)
target_link_libraries(shadercheck PRIVATE fitzel)

# Custom shaders against a real device (sandbox/tools/customshadercheck.cpp):
# every template and every graph node compiles, messages land on the user's
# line, a material and a post pass draw. Run it under FITZEL_RHI=vulkan as well.
add_executable(customshadercheck tools/customshadercheck.cpp
                                 src/CustomShader.cpp src/ShaderGraph.cpp src/ShaderGraphExamples.cpp
                                 src/ShaderPreview.cpp src/Primitives.cpp)
target_link_libraries(customshadercheck PRIVATE fitzel stb_headers nlohmann_json::nlohmann_json)
add_dependencies(customshadercheck sandbox_assets)   # lit.frag and custom/ next to it

# The shader editor's node canvas, driven by a simulated mouse and keyboard in a
# headless ImGui context (sandbox/tools/shadergraphcanvascheck.cpp). No GPU.
add_executable(shadergraphcanvascheck tools/shadergraphcanvascheck.cpp
                                      src/ShaderGraphCanvas.cpp src/ShaderGraph.cpp
                                      src/ShaderGraphExamples.cpp
                                      src/CustomShader.cpp src/UiStyle.cpp
                                      src/ShaderEditor.cpp src/ShaderParamsUi.cpp
                                      src/ShaderPreview.cpp src/GlslLanguage.cpp
                                      src/CodeEditor.cpp src/Primitives.cpp)
target_link_libraries(shadergraphcanvascheck PRIVATE fitzel imgui nlohmann_json::nlohmann_json)

# The browser's point shadows look their cube faces up by hand (cubeface.glsl);
# this holds that lookup against the driver's own samplerCube:
#   build/release/bin/cubefacecheck.exe sandbox/assets/shaders/cubeface.glsl
add_executable(cubefacecheck tools/cubefacecheck.cpp)
target_link_libraries(cubefacecheck PRIVATE fitzel)

# The spatial-audio check (sandbox/tools/audiocheck.cpp): drives one sound around
# a stationary listener through the engine's own API, so "I hear no direction"
# can be pinned on the device, the engine or the game instead of all three at
# once. Console program for the same reason as above -- it prints the device's
# channel count, and a ONE channel output is the single most likely reason for a
# world with no direction in it.
#   build/release/bin/audiocheck.exe content/sounds/swoosh.wav
add_executable(audiocheck tools/audiocheck.cpp)
target_link_libraries(audiocheck PRIVATE fitzel)

# occlusioncheck (sandbox/tools/occlusioncheck.cpp): occlusion culling must never
# change the picture. Known depth through the CPU half, then a town of boxes
# drawn with and without the culler along a nasty camera path, compared pixel by
# pixel. Exits non-zero when something hidden showed or too little was hidden.
#   build/linux/bin/occlusioncheck [--frames n] [--no-gl]
add_executable(occlusioncheck tools/occlusioncheck.cpp)
target_link_libraries(occlusioncheck PRIVATE fitzel)

# The city check (sandbox/tools/citycheck.cpp): generates a district over a
# straight, a sweeper and a hairpin and measures how far the worst SOLID piece
# reaches past the kerb. A tower overhanging the road is a wall you hit at speed
# on a stretch that looked clear, and neither the editor nor the panel's
# placed/skipped counters can show it -- from the generator's side those lots
# built fine. Exits non-zero if anything solid crosses the kerb.
#   build/release/bin/citycheck.exe
# (MultiShot.cpp comes along because the Camera component saves its shot list by
#  name -- Component.cpp calls into it, so anything that links the components
#  links this too. It pulls in nothing of its own.)
add_executable(citycheck tools/citycheck.cpp src/CityGen.cpp src/BuildingGen.cpp
                         src/Component.cpp src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                         src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(citycheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# housecheck -- every house preset laid out and built: rooms inside the
# footprint and reachable, openings in walls, the stair in the hall, living
# areas per WoFlV, valid centred meshes, and the parameters surviving the root
# component's save/load. Pure geometry, no GL.
#   build/release/bin/housecheck.exe [--obj <dir>]
# (Component.cpp and what it drags in come along because the parameters live on
#  a component -- the same list citycheck links for the same reason.)
add_executable(housecheck tools/housecheck.cpp src/HouseGen.cpp
                          src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                          src/EditMeshTools.cpp src/EditMeshSweep.cpp
                          src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(housecheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# staircheck (sandbox/tools/staircheck.cpp): every stair preset, and every kind x
# structure x railing x hand, comes out walkable -- treads that follow on, one
# rise each, convex plans, valid centred meshes, parameters that survive a
# save/load. Pure geometry, no GL.
#   build/linux/bin/staircheck [--obj <dir>] [--quiet]
add_executable(staircheck tools/staircheck.cpp src/StairGen.cpp
                          src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                          src/EditMeshTools.cpp src/EditMeshSweep.cpp
                          src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(staircheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# recordercheck (sandbox/tools/recordercheck.cpp): the game recorder without a
# window -- a take recorded from a moving scene (a body, a spinner, a figure, a
# spawn and a removal), saved and loaded back bit for bit, sampled forwards,
# backwards and between frames, replayed over a scene and put back; and a video
# written frame by frame (AVI always, MP4 when ffmpeg is there) and its file
# checked. No GL.
#   build/linux/bin/recordercheck [--out <dir>]
add_executable(recordercheck tools/recordercheck.cpp src/GameRecorder.cpp
                             src/RecorderSession.cpp src/VideoWriter.cpp src/VideoImport.cpp
                             src/SandboxMath.cpp src/CameraPath.cpp
                             src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                             src/EditMeshTools.cpp src/EditMeshSweep.cpp
                             src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(recordercheck PRIVATE fitzel stb_headers nlohmann_json::nlohmann_json)

# stairpanelcheck (sandbox/tools/stairpanelcheck.cpp): the Stairs window drawn
# through the editor's own Gui, a preset applied, scrolled top to bottom.
#   cd build/linux/bin && stairpanelcheck out.png [--preset 6] [--pages 3]
add_executable(stairpanelcheck tools/stairpanelcheck.cpp src/StairPanel.cpp src/StairGen.cpp
                               src/UiStyle.cpp src/Component.cpp src/Primitives.cpp
                               src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                               src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(stairpanelcheck PRIVATE fitzel imgui stb_headers nlohmann_json::nlohmann_json)

# addmenucheck (sandbox/tools/addmenucheck.cpp): every object in the Add menu
# carries its component; the filter; the menu worked by hand (type, Enter, click).
#   cd build/linux/bin && addmenucheck out.png
add_executable(addmenucheck tools/addmenucheck.cpp src/AddMenu.cpp src/UiStyle.cpp
                            src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                            src/EditMeshTools.cpp src/EditMeshSweep.cpp
                            src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(addmenucheck PRIVATE fitzel imgui stb_headers nlohmann_json::nlohmann_json)

# wavecheck (sandbox/tools/wavecheck.cpp): the wave editor -- WAV files with loop
# points at 16/24/32f, every edit and its undo, loop search and crossfade,
# analysis, the preview player (with a sound device), and with --panel a picture
# of the window drawn through the editor's own Gui.
#   cd build/linux/bin && wavecheck [--panel out.png]
add_executable(wavecheck tools/wavecheck.cpp src/WaveDoc.cpp src/WaveEditPanel.cpp
                         src/UiStyle.cpp src/FolderDialog.cpp)
target_compile_definitions(wavecheck PRIVATE WAVECHECK_PANEL)
target_link_libraries(wavecheck PRIVATE fitzel imgui stb_headers)
if(WIN32)
    target_link_libraries(wavecheck PRIVATE ole32 shell32)
endif()

# mixerspeedcheck (sandbox/tools/mixerspeedcheck.cpp): a sound through a channel
# with aux buses on it plays at its own speed (a node with several outputs read
# in pieces would run several times a period). Needs a sound device.
#   build/linux/bin/mixerspeedcheck
add_executable(mixerspeedcheck tools/mixerspeedcheck.cpp)
target_link_libraries(mixerspeedcheck PRIVATE fitzel)

# vst3check (sandbox/tools/vst3check.cpp): the VST3 host against vst3fixture, a
# plugin built for it (sandbox/tools/vst3fixture.cpp, a gain with a separate
# controller and an X11 editor): scan, parameters, state, the desk's JSON, the
# mixer's audio thread (given a sound device) and the editor (given a display).
# With --list / --plugin NAME [--editor SECONDS] it looks at installed plugins.
#   build/linux/bin/vst3check
if(FITZEL_VST3)
    find_package(X11 REQUIRED)
    set(_fzFixtureDir ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/vst3fixture)
    add_library(vst3fixture MODULE tools/vst3fixture.cpp)
    set_target_properties(vst3fixture PROPERTIES
        PREFIX "" OUTPUT_NAME FitzelTestGain CXX_VISIBILITY_PRESET hidden
        LIBRARY_OUTPUT_DIRECTORY ${_fzFixtureDir}/FitzelTestGain.vst3/Contents/${CMAKE_SYSTEM_PROCESSOR}-linux)
    target_link_libraries(vst3fixture PRIVATE vst3_pluginterfaces X11::X11)
    add_executable(vst3check tools/vst3check.cpp src/MixerDesk.cpp)
    target_link_libraries(vst3check PRIVATE fitzel nlohmann_json::nlohmann_json ${CMAKE_DL_LIBS})
    target_compile_definitions(vst3check PRIVATE FITZEL_VST3_FIXTURE_DIR="${_fzFixtureDir}")
    add_dependencies(vst3check vst3fixture)
endif()

# reverbzonecheck (sandbox/tools/reverbzonecheck.cpp): Reverb Zones without a
# window or a sound device -- buses made and found, sends opened inside a zone's
# box, renames followed. Component.cpp and its company come along as for housecheck.
#   build/linux/bin/reverbzonecheck
add_executable(reverbzonecheck tools/reverbzonecheck.cpp src/ReverbZones.cpp src/MixerDesk.cpp
                               src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                               src/EditMeshTools.cpp src/EditMeshSweep.cpp
                               src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(reverbzonecheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# treefellcheck -- trees felled one by one (game.clearTrees as a tank rolls
# through a wood) leave the forest exactly as a regeneration with those
# clearings would, at once and without regrowing the field. No GL.
#   build/linux/bin/treefellcheck
add_executable(treefellcheck tools/treefellcheck.cpp src/TreeField.cpp src/Ecology.cpp src/SandboxMath.cpp)
target_link_libraries(treefellcheck PRIVATE fitzel)

# citygamecheck -- the city game's simulation (CityGame.hpp) on a made-up valley:
# take-over, zoning along the roads (off roads, water, rails and each other,
# stable under the brush), growth by demand, money and calendar, pulling down,
# streets, save/load, three years without anything running away. Pure, no GL.
# `--scene <file.fitzel>` takes a real scene's towns over and prints the numbers.
#   build/linux/bin/citygamecheck
add_executable(citygamecheck tools/citygamecheck.cpp src/CityGame.cpp src/CityPlan.cpp src/CivicGen.cpp
                             src/StreetProps.cpp src/CityGen.cpp src/TownNav.cpp
                             src/StreetSign.cpp src/PolyFill.cpp
                             src/BuildingGen.cpp src/HouseGen.cpp
                             src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                             src/EditMeshTools.cpp src/EditMeshSweep.cpp
                             src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(citygamecheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# towncheck -- every town preset laid out and built on synthetic ground: one
# street per grid line, nothing solid in a carriageway, no overlapping or
# backwards buildings, lots kept out of a river / off a cliff / off a foreign
# road, bridges where streets cross water, determinism and save/load, and the
# cost (buildings, vertices, draws, ms). Pure geometry, no GL.
#   build/release/bin/towncheck.exe
add_executable(towncheck tools/towncheck.cpp src/CityPlan.cpp src/CivicGen.cpp src/StreetProps.cpp src/CityGen.cpp
                         src/TownNav.cpp
                         src/StreetSign.cpp src/PolyFill.cpp
                         src/BuildingGen.cpp src/HouseGen.cpp
                         src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                         src/EditMeshTools.cpp src/EditMeshSweep.cpp
                         src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(towncheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# towndump -- a generated town written out as plain data (materials, merged
# batches, streets, lamps) for a pipeline outside the editor: a level's own
# Blender build that wants the town's houses and its streets for a light bake.
#   build/linux/bin/towndump town.json out
add_executable(towndump tools/towndump.cpp src/CityPlan.cpp src/CivicGen.cpp src/StreetProps.cpp src/CityGen.cpp
                        src/TownNav.cpp
                        src/StreetSign.cpp src/PolyFill.cpp
                        src/BuildingGen.cpp src/HouseGen.cpp
                        src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                        src/EditMeshTools.cpp src/EditMeshSweep.cpp
                        src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(towndump PRIVATE fitzel nlohmann_json::nlohmann_json)

# The autosave check (sandbox/tools/autosavecheck.cpp): drives the crash-snapshot
# writer over a simulated afternoon of editing and round-trips a scene through a
# snapshot file. Autosave is the one subsystem whose failure is invisible -- a
# snapshot never written, or written with its material GUIDs lost, looks exactly
# like a working one until the day somebody needs it, and by then the work is
# gone. Built with FITZEL_PLAYER so ProjectIO leaves the exporter (icon writer,
# installer) out: the harness has no use for it.
#   build/release/bin/autosavecheck.exe [workDir]
# weathercheck (sandbox/tools/weathercheck.cpp): the weather presets, without a
# window. A preset that drops a field on the way through the project file makes a
# sky that is merely slightly wrong, which is the failure nobody spots until a
# scene has been authored against it -- so the round trip, the opt-outs and the
# "an untouched built-in is not written" rule are asserted here instead of looked
# at. Needs no GL: it is arithmetic and a JSON file.
#   build/release/bin/weathercheck.exe
add_executable(weathercheck tools/weathercheck.cpp src/WeatherPreset.cpp)

# signcheck (sandbox/tools/signcheck.cpp): the street-sign generator. The glyph
# cut (every letter into convex pieces, counters kept), capitals and sharp s,
# ink on the plate, the post model, entities and save/load -- and a PNG of every
# preset to look at. Pure geometry, no GL.
#   build/release/bin/signcheck.exe [out.png]
add_executable(signcheck tools/signcheck.cpp src/StreetSign.cpp src/PolyFill.cpp
                         src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                         src/EditMeshTools.cpp src/EditMeshSweep.cpp
                         src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(signcheck PRIVATE fitzel nlohmann_json::nlohmann_json stb_headers)

# signfontgen (sandbox/tools/signfontgen.cpp): bakes a TrueType font's outlines
# into sandbox/src/SignFont.inc. Only run to change the street signs' typeface;
# not part of the regular build.
#   signfontgen sandbox/tools/fonts/din1451alt.ttf sandbox/src/SignFont.inc
# trafficcheck (sandbox/tools/trafficcheck.cpp): the towns' traffic without a
# window. Vehicles move, never run into the one ahead, stop at red, buses call
# at their stops, people stay on their pavement -- over a few simulated minutes
# in real towns. Pure simulation, no GL.
#   build/release/bin/trafficcheck.exe
add_executable(trafficcheck tools/trafficcheck.cpp src/TrafficSim.cpp src/TramSim.cpp
                            src/TramRiders.cpp src/WalkPace.cpp
                            src/CityPlan.cpp src/CivicGen.cpp src/StreetProps.cpp src/CityGen.cpp
                            src/StreetSign.cpp src/PolyFill.cpp src/BuildingGen.cpp src/HouseGen.cpp
                            src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                            src/EditMeshTools.cpp src/EditMeshSweep.cpp
                            src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(trafficcheck PRIVATE fitzel nlohmann_json::nlohmann_json)

add_executable(signfontgen EXCLUDE_FROM_ALL tools/signfontgen.cpp)
target_include_directories(signfontgen PRIVATE ${imgui_SOURCE_DIR})
target_link_libraries(weathercheck PRIVATE fitzel glm::glm
                                           nlohmann_json::nlohmann_json)

add_executable(autosavecheck tools/autosavecheck.cpp src/Autosave.cpp
                             src/ProjectIO.cpp src/GameSettings.cpp
                             src/Selection.cpp
                             src/Component.cpp src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                             src/PropertyMeta.cpp src/MultiShot.cpp)
target_compile_definitions(autosavecheck PRIVATE FITZEL_PLAYER)
target_link_libraries(autosavecheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# The mesh-paint check (sandbox/tools/meshpaintcheck.cpp): paints a modelled box
# and then does everything the modelling tools can do to it. Paint lives on the
# mesh's corners, in an array parallel to the corners themselves -- an operation
# that moves one and not the other leaves the mesh drawing perfectly and the
# paint on the wrong faces some strokes later, which is not a thing anyone finds
# by looking at the viewport. Built with FITZEL_PLAYER, like the other harnesses.
#   build/release/bin/meshpaintcheck.exe
add_executable(meshpaintcheck tools/meshpaintcheck.cpp src/MeshPaint.cpp
                              src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/SandboxMath.cpp
                              src/CameraPath.cpp src/Component.cpp
                              src/Primitives.cpp src/PropertyMeta.cpp
                              src/MultiShot.cpp)
target_compile_definitions(meshpaintcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(meshpaintcheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# modelcheck (sandbox/tools/modelcheck.cpp): the loop cut and the per-face
# materials. Both fail without looking like failures -- a cut that lost track of
# which way round an edge it was measuring still splits every face and still
# draws, only the new edge zigzags; a face material is one array beside another,
# and an operation that moves one without the other puts a material on the wrong
# face several edits later. This measures the two things a screenshot cannot: that
# the cut is planar and leaves the surface closed, and that a dressing survives
# every operation and the scene file.
#   build/release/bin/modelcheck.exe
# modifiercheck (sandbox/tools/modifiercheck.cpp): the modifier stack's geometry
# and the stack itself -- closed where they must be closed, wound outward, paint
# and materials carried, hand-worked numbers where there are any.
#   build/release/bin/modifiercheck.exe
add_executable(modifiercheck tools/modifiercheck.cpp
                             src/EditMeshModifiers.cpp src/Modifiers.cpp src/MeshSimplify.cpp
                             src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                             src/SandboxMath.cpp src/CameraPath.cpp
                             src/Component.cpp src/Primitives.cpp
                             src/PropertyMeta.cpp src/MultiShot.cpp)
target_compile_definitions(modifiercheck PRIVATE FITZEL_PLAYER)
target_link_libraries(modifiercheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# proccheck (sandbox/tools/proccheck.cpp): the procedural graphs. Every node
# kind cooked and measured -- closed where it must be, wound outward, the right
# number of faces -- the graph's wiring rules (no loops, delete closes a chain),
# the file round trip, and the presets, cooked whole. `--scene <dir>` also
# writes a small project with each preset as an object, for viewcheck.
#   build/release/bin/proccheck.exe [--scene <dir>]
add_executable(proccheck tools/proccheck.cpp
                         src/ProcGraph.cpp src/ProcExpr.cpp src/ProcNodes.cpp src/ProcNodesBuild.cpp src/ProcNodesFurniture.cpp
                         src/ProcNodesInterior.cpp src/HouseGen.cpp
                         src/ProcNoise.cpp src/ProcNodesRock.cpp src/ProcRockTex.cpp src/UvOps.cpp
                         src/ProcNodesSvg.cpp src/Svg.cpp src/PolyFill.cpp
                         src/ProcPresets.cpp
                         src/EditMeshModifiers.cpp src/MeshSimplify.cpp
                         src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                         src/SandboxMath.cpp src/CameraPath.cpp
                         src/Component.cpp src/Primitives.cpp
                         src/PropertyMeta.cpp src/MultiShot.cpp)
target_compile_definitions(proccheck PRIVATE FITZEL_PLAYER)
target_link_libraries(proccheck PRIVATE fitzel stb_headers nlohmann_json::nlohmann_json)

# procpanelcheck (sandbox/tools/procpanelcheck.cpp): the Procedural window,
# driven with real ImGui mouse and key events in a frame nobody draws.
#   build/release/bin/procpanelcheck.exe
add_executable(procpanelcheck tools/procpanelcheck.cpp
                              src/ProcGraphPanel.cpp src/ProcGraphBakes.cpp src/ProcGraph.cpp src/ProcExpr.cpp src/ProcNodes.cpp src/ProcNodesBuild.cpp
                              src/ProcNodesFurniture.cpp src/ProcNodesInterior.cpp src/HouseGen.cpp
                              src/ProcNoise.cpp src/ProcNodesRock.cpp src/ProcRockTex.cpp src/UvOps.cpp
                              src/ProcNodesSvg.cpp src/Svg.cpp src/PolyFill.cpp
                              src/ProcPresets.cpp src/Modifiers.cpp
                              src/EditMeshModifiers.cpp src/MeshSimplify.cpp
                              src/EditorContext.cpp src/SceneGraph.cpp src/Selection.cpp
                              src/UiStyle.cpp src/ModelLibrary.cpp src/ViewportFrame.cpp
                              src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                              src/SandboxMath.cpp src/CameraPath.cpp
                              src/Component.cpp src/Primitives.cpp
                              src/PropertyMeta.cpp src/MultiShot.cpp src/FolderDialog.cpp)
target_link_libraries(procpanelcheck PRIVATE fitzel imgui stb_headers
                                             nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(procpanelcheck PRIVATE ole32 shell32)   # FolderDialog: the SVG node's Browse...
endif()

add_executable(modelcheck tools/modelcheck.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                          src/SandboxMath.cpp src/CameraPath.cpp
                          src/Component.cpp src/Primitives.cpp
                          src/PropertyMeta.cpp src/MultiShot.cpp)
target_compile_definitions(modelcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(modelcheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# uvcheck (sandbox/tools/uvcheck.cpp): the UV editor's operations without a
# window -- per-corner coordinates and seams surviving every mesh operation and
# the scene file, sticky selection, islands, transforms, the projections, the
# conformal unwrap (angles kept, pins held), packing and density.
#   build/linux/bin/uvcheck
add_executable(uvcheck tools/uvcheck.cpp src/UvOps.cpp
                       src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/EditMeshModifiers.cpp
                       src/MeshSimplify.cpp src/SandboxMath.cpp src/CameraPath.cpp
                       src/Component.cpp src/Primitives.cpp
                       src/PropertyMeta.cpp src/MultiShot.cpp)
target_compile_definitions(uvcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(uvcheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# uvpanelcheck (sandbox/tools/uvpanelcheck.cpp): the UV editor window driven by
# mouse and key events -- sticky clicks, B box, G/R/S live with typed numbers,
# Esc, Ctrl+Z -- and a picture of it.
#   cd build/linux/bin && ./uvpanelcheck out.png
add_executable(uvpanelcheck tools/uvpanelcheck.cpp src/UvPanel.cpp src/UvOps.cpp src/UiStyle.cpp
                            src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                            src/SandboxMath.cpp src/CameraPath.cpp
                            src/Component.cpp src/Primitives.cpp
                            src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(uvpanelcheck PRIVATE fitzel imgui stb_headers nlohmann_json::nlohmann_json)

# synthcheck (sandbox/tools/synthcheck.cpp): the modular synth, rendered offline
# and measured. Sound is where "it did not crash" says the least: a filter that
# is 6 dB off, an envelope timed in samples instead of seconds, a delay whose
# interpolation never runs -- all of those play perfectly happily. This renders
# patches with no audio device anywhere near them and measures the pitch, the
# envelope, what a filter held back and where a delay put its echo, plus the two
# invariants nobody hears until much later: that the block size does not change
# the sound, and that nothing leaves the Out that is not finite and in range.
#   build/release/bin/synthcheck.exe [--wav out.wav]
add_executable(synthcheck tools/synthcheck.cpp)
target_compile_definitions(synthcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(synthcheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# songcheck (sandbox/tools/songcheck.cpp): the song sequencer's engine rendered
# offline and measured to the sample -- notes on a synth patch and on a VST3
# instrument (vst3fixture's test synth), note-offs, loops, looping and trimmed
# clips, mute and solo, audio clips resampled, a tempo change, an edit while a
# chord rings, a note played by hand, every factory patch and drum, the song as
# JSON and as a MIDI file both ways, a bounce.
#   build/linux/bin/songcheck [--wav demo.wav]
add_executable(songcheck tools/songcheck.cpp)
target_compile_definitions(songcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(songcheck PRIVATE fitzel)
if(FITZEL_VST3)
    target_compile_definitions(songcheck PRIVATE FITZEL_VST3=1
        FITZEL_VST3_FIXTURE_DIR="${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/vst3fixture")
    target_link_libraries(songcheck PRIVATE ${CMAKE_DL_LIBS})
    add_dependencies(songcheck vst3fixture)
endif()

# musiccheck (sandbox/tools/musiccheck.cpp): MusicPlayer and the band analysis a
# rhythm game builds its chart from. The analysis is measured offline on a
# synthetic 120 BPM track; the song clock (start, pace, pause, lead-in) on the
# real device, skipped without one. With a song: --dump writes its bands as Lua.
#   build/release/bin/musiccheck.exe [song.mp3] [--dump bands.lua]
add_executable(musiccheck tools/musiccheck.cpp)
target_compile_definitions(musiccheck PRIVATE FITZEL_PLAYER)
target_link_libraries(musiccheck PRIVATE fitzel)

# synthplaycheck (sandbox/tools/synthplaycheck.cpp): the game's half of the
# synth -- a patch and a song saved in a throwaway project, a Synth component
# naming them, SynthSystem finding them and a real Lua script driving it through
# synth.*. Needs an audio device (skips without one).
#   build/release/bin/synthplaycheck.exe
add_executable(synthplaycheck tools/synthplaycheck.cpp
                              src/ScriptSystem.cpp src/SaveData.cpp src/SynthSystem.cpp src/SongSystem.cpp
                              src/ScriptNet.cpp src/NetRelay.cpp src/NetSocket.cpp src/ScriptLlm.cpp
                              src/Component.cpp src/PropertyMeta.cpp src/Primitives.cpp
                              src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/MultiShot.cpp src/SandboxMath.cpp)
target_include_directories(synthplaycheck PRIVATE src)
target_compile_definitions(synthplaycheck PRIVATE FITZEL_PLAYER)
target_link_libraries(synthplaycheck PRIVATE fitzel lua_dep glm::glm nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(synthplaycheck PRIVATE ws2_32)
endif()

# songplaycheck (sandbox/tools/songplaycheck.cpp): the game's half of the song
# sequencer -- a song saved in a throwaway project, a Song Player component
# naming it, SongSystem playing it on the device and a real Lua script steering
# it through song.* (mute a layer, tempo, bar and beat, seek). Needs an audio
# device (skips without one).
#   build/linux/bin/songplaycheck
add_executable(songplaycheck tools/songplaycheck.cpp
                             src/ScriptSystem.cpp src/SaveData.cpp src/SynthSystem.cpp src/SongSystem.cpp
                             src/ScriptNet.cpp src/NetRelay.cpp src/NetSocket.cpp src/ScriptLlm.cpp
                             src/Component.cpp src/PropertyMeta.cpp src/Primitives.cpp
                             src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/MultiShot.cpp src/SandboxMath.cpp)
target_include_directories(songplaycheck PRIVATE src)
target_compile_definitions(songplaycheck PRIVATE FITZEL_PLAYER)
target_link_libraries(songplaycheck PRIVATE fitzel lua_dep glm::glm nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(songplaycheck PRIVATE ws2_32)
endif()

# behaviourcheck (sandbox/tools/behaviourcheck.cpp): behaviour graphs -- every
# template and graphs built in code compiled to Lua and played out by the real
# ScriptSystem against a small world (positions, a player, a mouse, keys);
# the wiring rules, save/load, a runaway loop stopping only itself.
#   build/linux/bin/behaviourcheck
add_executable(behaviourcheck tools/behaviourcheck.cpp src/Behaviour.cpp
                              src/ScriptSystem.cpp src/SaveData.cpp src/SynthSystem.cpp src/SongSystem.cpp
                              src/ScriptNet.cpp src/NetRelay.cpp src/NetSocket.cpp src/ScriptLlm.cpp
                              src/Component.cpp src/PropertyMeta.cpp src/Primitives.cpp
                              src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/MultiShot.cpp src/SandboxMath.cpp)
target_include_directories(behaviourcheck PRIVATE src)
target_compile_definitions(behaviourcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(behaviourcheck PRIVATE fitzel lua_dep glm::glm nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(behaviourcheck PRIVATE ws2_32)
endif()

# luadoccheck (sandbox/tools/luadoccheck.cpp): the Lua reference is complete.
# Builds the script VM as Play does, lists every function and constant in the
# game / synth / music tables, and fails when docs/lua-scripting.md misses one
# -- or still shows a call that is no longer bound.
#   build/release/bin/luadoccheck.exe [docs/lua-scripting.md]
add_executable(luadoccheck tools/luadoccheck.cpp
                           src/ScriptSystem.cpp src/SaveData.cpp src/SynthSystem.cpp src/SongSystem.cpp
                           src/ScriptNet.cpp src/NetRelay.cpp src/NetSocket.cpp src/ScriptLlm.cpp
                           src/Component.cpp src/PropertyMeta.cpp src/Primitives.cpp
                           src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/MultiShot.cpp src/SandboxMath.cpp)
target_include_directories(luadoccheck PRIVATE src)
target_compile_definitions(luadoccheck PRIVATE FITZEL_PLAYER)
target_link_libraries(luadoccheck PRIVATE fitzel lua_dep glm::glm nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(luadoccheck PRIVATE ws2_32)
endif()

# llmcheck (sandbox/tools/llmcheck.cpp): llm.* and json.* from a real script --
# JSON round trip, a dead server answering with an error instead of a hang,
# llm.chat not blocking the frame, and (when Ollama runs here) a real answer
# decoded from JSON. Without Ollama that last part is skipped, not failed.
#   build/release/bin/llmcheck.exe
add_executable(llmcheck tools/llmcheck.cpp
                        src/ScriptSystem.cpp src/SaveData.cpp src/SynthSystem.cpp src/SongSystem.cpp
                        src/ScriptNet.cpp src/NetRelay.cpp src/NetSocket.cpp src/ScriptLlm.cpp
                        src/Component.cpp src/PropertyMeta.cpp src/Primitives.cpp
                        src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/MultiShot.cpp src/SandboxMath.cpp)
target_include_directories(llmcheck PRIVATE src)
target_compile_definitions(llmcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(llmcheck PRIVATE fitzel lua_dep glm::glm nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(llmcheck PRIVATE ws2_32)
endif()

# agentcheck (sandbox/tools/agentcheck.cpp): town_agents.lua headless -- a
# pretend grid town answers game.townPlaces / townPath, figures walk straight
# along what it hands out, the real model decides. Fails on a script error, no
# figure walking, a frame waiting for the model, or (with Ollama) no decision.
#   build/release/bin/agentcheck.exe [script.lua] [wall seconds]
add_executable(agentcheck tools/agentcheck.cpp
                          src/ScriptSystem.cpp src/SaveData.cpp src/SynthSystem.cpp src/SongSystem.cpp
                          src/ScriptNet.cpp src/NetRelay.cpp src/NetSocket.cpp src/ScriptLlm.cpp
                          src/Component.cpp src/PropertyMeta.cpp src/Primitives.cpp
                          src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/MultiShot.cpp src/SandboxMath.cpp)
target_include_directories(agentcheck PRIVATE src)
target_compile_definitions(agentcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(agentcheck PRIVATE fitzel lua_dep glm::glm nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(agentcheck PRIVATE ws2_32)
endif()

# projectcheck (sandbox/tools/projectcheck.cpp): does a project hold together, without
# a window? Every scene loads and finds what it refers to, every Lua script
# compiles, and the start scene's scripts run headless for a few game seconds
# (keys pressed now and then) -- errors with file:line, --json for the
# Leitstand's Fitzel agent, which runs it after every change.
#   build/linux/bin/projectcheck <project> [--seconds N] [--expect-log RE] [--json]
add_executable(projectcheck tools/projectcheck.cpp src/Behaviour.cpp
                            src/ScriptSystem.cpp src/ScriptBridge.cpp src/SaveData.cpp src/SynthSystem.cpp src/SongSystem.cpp
                            src/ScriptNet.cpp src/NetRelay.cpp src/NetSocket.cpp src/ScriptLlm.cpp
                            src/ProjectIO.cpp src/GameSettings.cpp src/Selection.cpp src/SceneGraph.cpp
                            src/ModelLibrary.cpp src/Component.cpp src/PropertyMeta.cpp src/Primitives.cpp
                            src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/MultiShot.cpp
                            src/SandboxMath.cpp)
target_include_directories(projectcheck PRIVATE src)
target_compile_definitions(projectcheck PRIVATE FITZEL_PLAYER FITZEL_CONTENT_DIR="${CMAKE_SOURCE_DIR}/content")
target_link_libraries(projectcheck PRIVATE fitzel lua_dep glm::glm nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(projectcheck PRIVATE ws2_32)
endif()

# fitzelserver (sandbox/tools/fitzelserver.cpp): the dedicated lockstep relay
# for multiplayer games -- the same NetRelay a player hosts from inside the game
# with net.serve, on its own so the game outlives the host.
#   build/release/bin/fitzelserver.exe [--port 27960] [--turn-ms 100] [--max-clients 64]
#   build/release/bin/fitzelserver.exe --probe host[:port]
# For a Linux server, steelwars/server/build.sh builds it static and packs it
# with setup.sh (a systemd service).
add_executable(fitzelserver tools/fitzelserver.cpp src/NetRelay.cpp src/NetSocket.cpp)
target_include_directories(fitzelserver PRIVATE src)
if(WIN32)
    target_link_libraries(fitzelserver PRIVATE ws2_32)
endif()

# fitzelgeo (sandbox/tools/fitzelgeo.cpp): the local geometry cache behind the
# world generator's "Real place" -- map pictures, elevation tiles and
# OpenStreetMap geometry, fetched once (through curl, as a child process) and
# served from disk after that. The editor starts it when it is not running.
#   build/linux/bin/fitzelgeo [--port 8742] [--bind 127.0.0.1] [--cache DIR] [--offline]
#   build/linux/bin/fitzelgeo --probe [host:port]
#   build/linux/bin/fitzelgeo --prefetch LAT LON SIZE_M
add_executable(fitzelgeo tools/fitzelgeo.cpp src/GeoTiles.cpp src/GeoNet.cpp)
target_include_directories(fitzelgeo PRIVATE src)
target_link_libraries(fitzelgeo PRIVATE glm::glm nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(fitzelgeo PRIVATE ws2_32)
endif()
# The editor starts it from its own folder: build it with the editor.
add_dependencies(sandbox fitzelgeo)

# webplayer (sandbox/tools/webplayer.cpp): the browser that plays a web export --
# File > Test in Browser, "Web" beside Play -- in the editor's Web browser view
# (--embed: drawn offscreen, pictures over src/WebFrames.hpp; Linux) or a
# window of its own. The system's own web view
# (WebKitGTK / WebView2 / WKWebView) through the header-only webview library,
# and the export served from the same process with the headers its threads need
# (src/WebServe.hpp). No browser is built or shipped. On Linux it needs
# WebKitGTK's development files (libwebkit2gtk-4.1-dev); without them it is
# left out and the editor says so.
#   build/linux/bin/webplayer <export folder | URL> [--size 1280x720] [--title T]
#   build/linux/bin/webplayer --selftest
set(FITZEL_WEBPLAYER_LIBS "")
set(FITZEL_HAVE_WEBPLAYER OFF)
if(WIN32)
    set(FITZEL_WEBPLAYER_LIBS ws2_32 advapi32 ole32 shell32 shlwapi user32 version)
    set(FITZEL_HAVE_WEBPLAYER ON)
elseif(APPLE)
    set(FITZEL_WEBPLAYER_LIBS "-framework WebKit" dl)
    set(FITZEL_HAVE_WEBPLAYER ON)
else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(FITZEL_WEBKITGTK QUIET IMPORTED_TARGET webkit2gtk-4.1 gtk+-3.0)
    endif()
    if(FITZEL_WEBKITGTK_FOUND)
        set(FITZEL_WEBPLAYER_LIBS PkgConfig::FITZEL_WEBKITGTK dl)
        set(FITZEL_HAVE_WEBPLAYER ON)
    else()
        message(STATUS "webplayer: WebKitGTK not found (libwebkit2gtk-4.1-dev) -- Test in Browser is left out")
    endif()
endif()
if(FITZEL_HAVE_WEBPLAYER)
    add_executable(webplayer tools/webplayer.cpp src/WebServe.cpp src/GeoNet.cpp)
    target_include_directories(webplayer PRIVATE src ${webview_SOURCE_DIR}/core/include)
    target_link_libraries(webplayer PRIVATE nlohmann_json::nlohmann_json ${FITZEL_WEBPLAYER_LIBS})
    if(WIN32)
        target_include_directories(webplayer PRIVATE ${mswebview2_SOURCE_DIR}/build/native/include)
        # A window, not a console; main() stays the entry point.
        set_target_properties(webplayer PROPERTIES WIN32_EXECUTABLE TRUE)
        if(MSVC)
            target_link_options(webplayer PRIVATE /ENTRY:mainCRTStartup)
        endif()
    endif()
    add_dependencies(sandbox webplayer)
endif()

# webplayercheck (sandbox/tools/webplayercheck.cpp): the server behind the
# browser window -- what a request path may reach, the types and the isolation
# headers, over real loopback requests -- and, where a display and the
# webplayer are there, `webplayer --selftest`: cross-origin isolation,
# SharedArrayBuffer, WebGL 2 and a worker sharing memory with the page.
#   cd build/linux/bin && ./webplayercheck [--no-window]
add_executable(webplayercheck tools/webplayercheck.cpp src/WebServe.cpp src/GeoNet.cpp)
target_include_directories(webplayercheck PRIVATE src)
target_link_libraries(webplayercheck PRIVATE nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(webplayercheck PRIVATE ws2_32)
endif()

# geocheck (sandbox/tools/geocheck.cpp): the world generator's real places
# without a window -- tile maths, the cache's tile format, multipolygon rings,
# clipping, the measured ground's seams and the planner's decisions on a made-up
# village; with --live LAT LON SIZE a real square through fitzelgeo, twice (the
# second time from the cache).
#   build/linux/bin/geocheck
#   build/linux/bin/geocheck --live 51.3157 9.4979 1500 [--map plan.ppm]
add_executable(geocheck tools/geocheck.cpp
                        src/GeoClient.cpp src/GeoNet.cpp src/GeoPlan.cpp src/GeoTiles.cpp
                        src/WorldGen.cpp src/RiverGen.cpp src/SandboxMath.cpp src/SunPosition.cpp
                        src/CityPlan.cpp src/CivicGen.cpp src/StreetProps.cpp src/CityGen.cpp
                        src/TownNav.cpp src/StreetSign.cpp src/PolyFill.cpp
                        src/BuildingGen.cpp src/HouseGen.cpp src/Ecology.cpp
                        src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                        src/EditMeshTools.cpp src/EditMeshSweep.cpp
                        src/PropertyMeta.cpp src/MultiShot.cpp)
target_include_directories(geocheck PRIVATE src)
target_compile_definitions(geocheck PRIVATE FITZEL_PLAYER)
target_link_libraries(geocheck PRIVATE fitzel glm::glm nlohmann_json::nlohmann_json stb_headers)
if(WIN32)
    target_link_libraries(geocheck PRIVATE ws2_32)
endif()

# netcheck (sandbox/tools/netcheck.cpp): the relay end to end over loopback --
# rooms, lobby, START, paced TURNs carrying every player's orders in the same
# order to everyone, HASH mismatch -> DESYNC, a player dropping out -> LEFT.
#   build/release/bin/netcheck.exe
add_executable(netcheck tools/netcheck.cpp src/NetRelay.cpp src/NetSocket.cpp)
target_include_directories(netcheck PRIVATE src)
if(WIN32)
    target_link_libraries(netcheck PRIVATE ws2_32)
endif()

# importcheck (sandbox/tools/importcheck.cpp): a model authored as many objects
# has to arrive as many objects. This one fails without any symptom at all -- a
# structured import that silently collapses still draws the right picture, it is
# just one entity where there should be twenty, and you find out when you try to
# select a wheel and get the car. Checks that a .glb yields its nodes, that the
# textures living inside the file reach them, and that each part's reported
# centre puts it back where the flat import has it.
#   build/release/bin/importcheck.exe [model.glb ...]
add_executable(importcheck tools/importcheck.cpp)
target_link_libraries(importcheck PRIVATE fitzel)

# softcheck (sandbox/tools/softcheck.cpp): drops each kind of soft body on a
# floor and measures the wobble. A soft body has no transform to inspect -- it is
# a cloud of particles -- so "it simulated" and "it silently handed back its rest
# pose" look identical in a screenshot. This is where the difference is caught.
#   build/release/bin/softcheck.exe
add_executable(softcheck tools/softcheck.cpp src/SoftBodySystem.cpp
                         src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/SandboxMath.cpp src/CameraPath.cpp
                         src/Component.cpp src/Primitives.cpp src/PropertyMeta.cpp
                         src/MultiShot.cpp)
target_compile_definitions(softcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(softcheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# viewcheck (sandbox/tools/viewcheck.cpp): renders a project's scene offscreen
# and writes it to a PNG. Every other harness measures; this one LOOKS, which is
# the only way to answer whether a wall is wearing the brick or the default grey.
# Draws through scenesubmit::submit -- the same code the editor draws through --
# because a harness with its own submit loop would eventually show a picture the
# screen does not, and a wrong answer that looks like evidence is worse than none.
# Links imgui for ImGuizmo alone: the editor composes every object's matrix with
# it, and a second implementation would be a picture of a slightly different scene.
#   build/release/bin/viewcheck.exe <projectFolder> [out.png] [--size WxH]
add_executable(viewcheck tools/viewcheck.cpp src/SceneSubmit.cpp src/Decals.cpp
                         src/EditMeshModifiers.cpp src/Modifiers.cpp src/MeshSimplify.cpp
                         src/BuildingGen.cpp
                         src/SceneGraph.cpp src/SandboxMath.cpp src/CameraPath.cpp
                         src/ProjectIO.cpp src/GameSettings.cpp
                         src/Selection.cpp
                         src/ModelLibrary.cpp src/Component.cpp
                         src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                         src/PropertyMeta.cpp src/MultiShot.cpp)
target_compile_definitions(viewcheck PRIVATE FITZEL_PLAYER
    # The same engine content root the editor falls back to, so a material's
    # textures resolve here too -- a harness that renders textured surfaces
    # untextured would lie about the one question it exists to answer.
    FITZEL_CONTENT_DIR="${CMAKE_SOURCE_DIR}/content")
target_link_libraries(viewcheck PRIVATE fitzel imgui stb_headers
                                        nlohmann_json::nlohmann_json)

# mixercheck (sandbox/tools/mixercheck.cpp): draws the Mixer panel and writes a
# picture of it. viewcheck's trick applied to a panel -- it calls the editor's own
# mixerui::drawPanel through the editor's own Gui, so what comes out of it is the
# panel and not a drawing of one. Opening the editor to look at a fader cap costs
# four steps and a Play; this costs one command.
#   build/release/bin/mixercheck.exe [out.png] [--size WxH]
# matpreviewcheck (sandbox/tools/matpreviewcheck.cpp): the Materials panel's preview
# for a row of typical materials, written to a PNG.
#   build/release/bin/matpreviewcheck.exe [out.png] [base.png normal.jpg]
add_executable(matpreviewcheck tools/matpreviewcheck.cpp src/MaterialPreview.cpp)
target_link_libraries(matpreviewcheck PRIVATE fitzel stb_headers nlohmann_json::nlohmann_json)

add_executable(mixercheck tools/mixercheck.cpp src/MixerPanel.cpp src/MixerDesk.cpp src/UiStyle.cpp)
target_link_libraries(mixercheck PRIVATE fitzel imgui stb_headers nlohmann_json::nlohmann_json)

# rivercheck (sandbox/tools/rivercheck.cpp): the water is the only thing here
# that both READS the terrain and WRITES it, and that pairing fails in two ways
# nobody can see. The bed creeps -- a solve that catches sight of its own cut
# sinks the channel a little further every drag, invisible at two centimetres a
# time and a canyon by the evening. Or the ground does not come back: move a
# course and the abandoned trench stays, or the hill sculpted beside it is quietly
# eaten. There is no undo for the height field (the cut is derived, not stored),
# so a wrong difference is wrong for good.
#
# So it measures: ten re-cuts must leave the field bit-identical, a moved course
# must give its ground back to the millimetre, a sculpt beside the water must come
# through untouched, and every profile must descend or SAY that it could not. Then
# it renders the courses through the real river.vert/river.frag over the ground
# they cut, because whether water looks like water has no other answer.
#   build/release/bin/rivercheck.exe [outDir] [shaderDir]
add_executable(rivercheck tools/rivercheck.cpp src/RiverGen.cpp src/RiverSystem.cpp
                          src/SandboxMath.cpp src/CameraPath.cpp)
target_link_libraries(rivercheck PRIVATE fitzel glfw glm::glm
                                         stb_headers nlohmann_json::nlohmann_json)

# treecheck (sandbox/tools/treecheck.cpp): the tree generator end to end. Grows
# every preset, checks the mesh (finite, in range, unit normals, the height asked
# for), that it is deterministic and that a leaf edit leaves the wood alone, writes
# the .glb and loads it back the way a vegetation species does -- then draws each
# tree in the generator's own studio to a PNG, because whether it looks like a tree
# has no arithmetic answer. Run from the directory the shaders were copied to:
#   cd build/release/bin && treecheck.exe <outDir> [--preset oak] [--seed n]
add_executable(treecheck tools/treecheck.cpp src/TreeGen.cpp src/TreeGlb.cpp src/TreePreview.cpp)
target_compile_definitions(treecheck PRIVATE FITZEL_CONTENT_DIR="${CMAKE_SOURCE_DIR}/content")
target_link_libraries(treecheck PRIVATE fitzel glfw glm::glm
                                        stb_headers nlohmann_json::nlohmann_json)

# treepanelcheck (sandbox/tools/treepanelcheck.cpp): the Tree generator window
# drawn through the editor's own Gui, written to a PNG -- mixercheck's trick.
#   cd build/release/bin && treepanelcheck.exe out.png [--scroll 900]
add_executable(treepanelcheck tools/treepanelcheck.cpp src/TreeGenPanel.cpp src/TreeGen.cpp
                              src/TreeGlb.cpp src/TreePreview.cpp src/UiStyle.cpp)
target_compile_definitions(treepanelcheck PRIVATE FITZEL_CONTENT_DIR="${CMAKE_SOURCE_DIR}/content")
target_link_libraries(treepanelcheck PRIVATE fitzel imgui stb_headers nlohmann_json::nlohmann_json)

# retargetcheck (sandbox/tools/retargetcheck.cpp): retargeting without a window.
# Finds Blender and converts a motion with it, maps the motion's skeleton and a
# character's onto the humanoid template (plus synthetic Mixamo / Unreal / BVH
# skeletons whose maps are known), compares the transfer bone by bone with a
# reference clip, bakes it with the rig repairs and loads the result back
# through the engine's loader.
#   build/release/bin/retargetcheck.exe [--src motion.fbx] [--target char.glb]
add_executable(retargetcheck tools/retargetcheck.cpp src/Retarget.cpp src/RetargetRig.cpp
                             src/RetargetGlb.cpp src/RigGlb.cpp src/Blender.cpp)
target_link_libraries(retargetcheck PRIVATE fitzel cgltf_dep stb_headers nlohmann_json::nlohmann_json)

# retargetpanelcheck (sandbox/tools/retargetpanelcheck.cpp): the Retarget
# animations window drawn through the editor's own Gui, written to a PNG -- on a
# copy of a character in the temp folder, never the project's own file.
#   cd build/release/bin && retargetpanelcheck.exe out.png [--clip 1 --time 6.8 --tab 1]
add_executable(retargetpanelcheck tools/retargetpanelcheck.cpp src/RetargetPanel.cpp src/RetargetPreview.cpp
                                  src/Retarget.cpp src/RetargetRig.cpp src/RetargetGlb.cpp src/RigGlb.cpp src/Blender.cpp
                                  src/FolderDialog.cpp src/UiStyle.cpp)
target_link_libraries(retargetpanelcheck PRIVATE fitzel imgui cgltf_dep stb_headers nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(retargetpanelcheck PRIVATE ole32 shell32)
endif()
# holdposepanelcheck (sandbox/tools/holdposepanelcheck.cpp): the Hold Pose Studio
# window drawn through the editor's own Gui and written to a PNG -- on copies of
# a set of arms, its Lua table and its weapons in the temp folder. --write also
# writes a pose and reads it back (the hands must be where they were put).
#   cd build/release/bin && holdposepanelcheck out.png --project <dir> --arms models/fps_arms.glb
add_executable(holdposepanelcheck tools/holdposepanelcheck.cpp src/HoldPosePanel.cpp src/HoldPose.cpp
                                  src/RetargetPreview.cpp src/Retarget.cpp src/RetargetRig.cpp
                                  src/RetargetGlb.cpp src/LimbIK.cpp src/UiStyle.cpp)
target_link_libraries(holdposepanelcheck PRIVATE fitzel imgui cgltf_dep stb_headers nlohmann_json::nlohmann_json)

# imagecheck (sandbox/tools/imagecheck.cpp): the Image editor's core without a
# window -- strokes, undo, blend modes, selections, transforms, filters, files, text.
#   build/release/bin/imagecheck.exe [outDir]
add_executable(imagecheck tools/imagecheck.cpp src/ImageDoc.cpp src/ImageOps.cpp src/ImageFx.cpp src/ImagePsd.cpp src/ImageAvif.cpp
                          src/ImageTrace.cpp src/Svg.cpp)
target_link_libraries(imagecheck PRIVATE fitzel stb_headers fitzel_avif)

# imagepanelcheck (sandbox/tools/imagepanelcheck.cpp): the Image editor window
# drawn through the editor's own Gui, on a picture painted with the tools' API.
# --comfy URL has a real ComfyUI paint a picture through the prompt window.
#   cd build/release/bin && imagepanelcheck.exe out.png [--tool 3] [--filter 5] [--welcome]
add_executable(imagepanelcheck tools/imagepanelcheck.cpp src/ImageEditPanel.cpp src/ImageCanvas.cpp
                               src/ImageIcons.cpp src/ImageDoc.cpp src/ImageOps.cpp src/ImageFx.cpp src/ImagePsd.cpp src/ImageAvif.cpp
                               src/ImageTrace.cpp src/Svg.cpp
                               src/ImagePrompt.cpp src/ComfyUi.cpp src/NetSocket.cpp
                               src/ImageUpscale.cpp src/UpscaleJob.cpp src/Upscale.cpp src/ModelWeights.cpp
                               src/ImageMaterial.cpp src/MaterialBuild.cpp
                               src/FolderDialog.cpp src/UiStyle.cpp)
target_link_libraries(imagepanelcheck PRIVATE fitzel imgui stb_headers nlohmann_json::nlohmann_json fitzel_avif)
if(WIN32)
    target_link_libraries(imagepanelcheck PRIVATE ole32 shell32 ws2_32)
endif()

# levelcheck (sandbox/tools/levelcheck.cpp): one seed, one whole race scene.
# Everything a level generator can get wrong is invisible from a screenshot and
# expensive to find by driving -- a corner tighter than the craft can hold looks
# like a corner you keep crashing in; a checkpoint whose centre is off the road
# is dropped from the opponents' list while the player still has to fly it (a
# lap nobody can complete); one the AI's racing line cannot reach is never
# satisfied (a field that never finishes one); a flipped banking sign grades the
# corridor as the mirror image of the road above it; a span naming a control
# point that does not exist is skipped in silence, so the bridge is just absent;
# and a seed that is plumbed through and then ignored takes twenty rerolls to
# notice. So the generator is measured instead -- and over a few hundred seeds,
# because "works for seed 1, undrivable for seed 137" has no other way of being
# found.
#
# No GL and no window: levelgen takes plain data and gives plain data back,
# which is the whole reason it is split from the apply step.
#   build/release/bin/levelcheck.exe
add_executable(levelcheck tools/levelcheck.cpp
                          src/LevelGen.cpp src/SandboxMath.cpp
                          src/RoadSide.cpp src/RoadLoop.cpp
                          src/CityGen.cpp src/BuildingGen.cpp
                          src/Component.cpp src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                          src/PropertyMeta.cpp src/MultiShot.cpp)
target_compile_definitions(levelcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(levelcheck PRIVATE fitzel glm::glm nlohmann_json::nlohmann_json)

# worldcheck (sandbox/tools/worldcheck.cpp): the world generator's claim is that
# its parts agree, and every way they can fail to is invisible in one screenshot
# of one seed -- a river that climbs (the solver still cuts it a trench), a town
# on ground it cannot stand on (nothing levels a site, so the lots are simply not
# built), a town in the river, a town no road reaches, a road ending short of
# the town's edge street (neither T nor X: two ribbons overlapping), a road
# through water that is not on a bridge (graded into the river bed), a bridge
# span naming a control point that does not exist (skipped in silence), farms
# and rocks on the roads. So every region is planned over a dozen seeds and
# measured; --map draws one plan as a picture.
#   build/linux/bin/worldcheck [--map out.ppm region seed size]
add_executable(worldcheck tools/worldcheck.cpp
                          src/WorldGen.cpp src/GeoPlan.cpp src/GeoTiles.cpp
                          src/RiverGen.cpp src/SandboxMath.cpp src/SunPosition.cpp
                          src/CityPlan.cpp src/CivicGen.cpp src/StreetProps.cpp src/CityGen.cpp
                          src/TownNav.cpp src/StreetSign.cpp src/PolyFill.cpp
                          src/BuildingGen.cpp src/HouseGen.cpp
                          src/Component.cpp src/Primitives.cpp src/EditMesh.cpp
                          src/EditMeshTools.cpp src/EditMeshSweep.cpp
                          src/PropertyMeta.cpp src/MultiShot.cpp)
target_compile_definitions(worldcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(worldcheck PRIVATE fitzel glm::glm nlohmann_json::nlohmann_json)

# roadcheck (sandbox/tools/roadcheck.cpp): a scene holds SEVERAL roads, and
# every way that can quietly collapse back into one is invisible in the viewport
# -- only the last road's corridor graded, a second Build sinking a road a little
# further, the ground query answering for one of them (or for the flyover
# overhead), a save that keeps one, a delete that frees a road the undo history
# still points at, or the vegetation mowing the gap between two of them because
# their centrelines arrived joined.
#
# ...and then what happens where two of them MEET: a crossing is detected rather
# than authored (see RoadJunction.hpp), so the harness also measures that one
# meeting is reported once and not four times, that both branches really do come
# to the same height and only near the junction, that lifting a branch past the
# clearance still gives an over/under, that a ring does not meet itself at its
# own start line while a figure-of-eight does meet itself once, that a road
# ending alongside another is not read as a T while one ending head-on is, that
# the apron is collided and not merely drawn, that a scene load re-derives every
# junction without a Build -- and, the one the two-pass build is most likely to
# have broken, that a second Build over a junction is still identical.
#
# All of it against real RoadSystems (a GL context is opened for the materials;
# nothing is drawn).
#   build/release/bin/roadcheck.exe [shaderDir]
add_executable(roadcheck tools/roadcheck.cpp
                         src/LevelGen.cpp
                         src/RoadSet.cpp src/RoadSystem.cpp src/RoadBridge.cpp
                         src/RoadTunnel.cpp src/RoadLoop.cpp src/RoadJunction.cpp
                         src/RoadSide.cpp src/RoadEdit.cpp src/ViewportFrame.cpp
                         src/RoadDecal.cpp src/CityGen.cpp src/BuildingGen.cpp
                         src/HouseGen.cpp src/CityPlan.cpp src/CivicGen.cpp src/StreetProps.cpp src/CitySystem.cpp
                         src/StreetSign.cpp src/PolyFill.cpp
                         src/Component.cpp src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                         src/PropertyMeta.cpp src/MultiShot.cpp
                         src/SandboxMath.cpp)
target_compile_definitions(roadcheck PRIVATE FITZEL_PLAYER
    FITZEL_CONTENT_DIR="${CMAKE_SOURCE_DIR}/content"
    FITZEL_TEXTURE_DIR="${CMAKE_SOURCE_DIR}/content/textures")
target_link_libraries(roadcheck PRIVATE fitzel glfw glm::glm
                                        nlohmann_json::nlohmann_json)

# The multishot check (sandbox/tools/shotcheck.cpp): runs the shot director over
# a parked car, a fast one, a lorry and a slope, and measures what a camera fault
# actually looks like -- the subject leaving the frame, the eye going through the
# ground, a shot repeating itself. None of that is visible in the editor, because
# the editor shows you the picture from inside the mistake.
#   build/release/bin/shotcheck.exe
add_executable(shotcheck tools/shotcheck.cpp src/MultiShot.cpp)
target_link_libraries(shotcheck PRIVATE glm::glm)

# prefabeditcheck -- editing a prefab away from the scene. The one mode that
# swaps the document out from under everything: it has to hand the scene and its
# undo history back exactly as they were, and it has to save over the prefab's own
# file under the prefab's own GUID. A fresh GUID would orphan every instance
# already placed, and neither fault says anything at the time. Runs the real
# save/load path; no GL, no window.
#   build/release/bin/prefabeditcheck.exe
# editorcheck (sandbox/tools/editorcheck.cpp): the editor's core as the tools
# outside main() see it (EditorContext), and those tools, without a window: an
# asset dropped on the scene (a material dresses the object or the face under
# the cursor, as one undo step; a drop on empty sky does nothing), the mesh
# paint brush (a held stroke paints and splits, and undoes as one step) and the
# ground brushes' drag (a stamp every so many metres, erase every frame), and
# the viewport's marks (drawn in front of the camera, never from behind it) and
# selecting in it (click, cycle, Ctrl toggle and box, click-to-place), and the
# transform gizmo dragged with real mouse events (move, Ctrl grid, multi-select,
# a face moved and scaled, one undo step per drag), and the 3D cursor (placed
# with Shift+Right-click, the Shift+S menu, the snap operations), and the
# modelling mode (a solid made a mesh, an edit and a modal edit as one undo step,
# a face picked by a click, G driven by real keys).
#   build/release/bin/editorcheck.exe
# assistcheck (sandbox/tools/assistcheck.cpp): the language model's help against a
# real Ollama -- the Lua editor's suggestions and Ctrl+I, the Assistant window
# making and scripting objects through its tools. Exit 3 when no server answers.
#   cd build/linux/bin && ./assistcheck [outDir] [http://host:11434]
add_executable(assistcheck tools/assistcheck.cpp
                           src/AssistantPanel.cpp src/AssistantTools.cpp src/Ollama.cpp src/CodeAssist.cpp
                           src/CodeEditor.cpp src/ScriptEditor.cpp src/LuaCompletion.cpp
                           src/CSharpProject.cpp src/CSharpHost.cpp
                           src/ScriptSystem.cpp src/SaveData.cpp src/SynthSystem.cpp src/SongSystem.cpp
                           src/ScriptNet.cpp src/NetRelay.cpp src/NetSocket.cpp src/ScriptLlm.cpp
                           src/EditorContext.cpp src/ViewportFrame.cpp src/SceneOps.cpp src/PrefabSystem.cpp
                           src/ProjectIO.cpp src/GameSettings.cpp src/AnimGraph.cpp
                           src/IconEmbed.cpp src/InstallerBuild.cpp src/WebBudget.cpp
                           src/SceneGraph.cpp src/Selection.cpp src/ModelLibrary.cpp src/Component.cpp
                           src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                           src/PropertyMeta.cpp src/MultiShot.cpp src/SandboxMath.cpp)
target_include_directories(assistcheck PRIVATE src)
target_link_libraries(assistcheck PRIVATE fitzel imgui lua_dep glm::glm nlohmann_json::nlohmann_json
                                          stb_headers tinyexr_dep)
if(WIN32)
    target_link_libraries(assistcheck PRIVATE ws2_32 shell32)
endif()
add_dependencies(assistcheck sandbox_assets)   # the manuals it looks things up in

add_executable(editorcheck tools/editorcheck.cpp
                           src/EditorContext.cpp src/ViewportFrame.cpp src/SceneDrop.cpp src/SandboxMath.cpp
                           src/MeshPaint.cpp src/MeshPaintPanel.cpp src/UiStyle.cpp
                           src/GroundBrush.cpp src/ViewportOverlay.cpp src/ObjectIcons.cpp
                           src/Pictogram.cpp src/ViewportPick.cpp
                           src/TransformGizmo.cpp src/ModelingTools.cpp src/Cursor3D.cpp
                           src/ModelMode.cpp src/ModelingKeys.cpp src/VehicleGizmo.cpp
                           src/ViewportHud.cpp src/GameSettings.cpp src/SceneOps.cpp src/PrefabSystem.cpp src/ProjectIO.cpp
                           src/AnimGraph.cpp src/Areas.cpp src/AreaTree.cpp src/ToolbarIcons.cpp src/WindowIcons.cpp src/CadIcons.cpp
                           src/IconEmbed.cpp src/InstallerBuild.cpp src/WebBudget.cpp
                           src/AssetsPanel.cpp src/AssetDrop.cpp src/VideoImport.cpp
                           src/UnityImportPanel.cpp src/FolderDialog.cpp
                           src/UiOverlayPanel.cpp src/UiOverlay.cpp
                           src/SceneGraph.cpp src/Selection.cpp
                           src/ModelLibrary.cpp src/Component.cpp
                           src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                           src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(editorcheck PRIVATE fitzel imgui stb_headers tinyexr_dep
                                          nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(editorcheck PRIVATE ole32 shell32)   # the folder picker
endif()

add_executable(prefabeditcheck tools/prefabeditcheck.cpp
                               src/PrefabEdit.cpp src/PrefabSystem.cpp src/AnimGraph.cpp
                               src/ProjectIO.cpp src/GameSettings.cpp
                               src/SceneGraph.cpp src/Selection.cpp
                               src/ModelLibrary.cpp src/Component.cpp
                               src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                               src/PropertyMeta.cpp src/MultiShot.cpp)
target_compile_definitions(prefabeditcheck PRIVATE FITZEL_PLAYER)
target_link_libraries(prefabeditcheck PRIVATE fitzel imgui stb_headers
                                              nlohmann_json::nlohmann_json)

# splineplacecheck -- objects placed along a spline path: at the right spacing,
# on the right SIDE (the spline frame's "right" is the traveller's left, which a
# symmetric fence never showed), and copied as whole subtrees that keep their own
# prefab links and gain none. All of it looks like a plausible row of objects in
# the viewport. A bare path builds no geometry, so no GL, no window.
#   build/release/bin/splineplacecheck.exe
add_executable(splineplacecheck tools/splineplacecheck.cpp
                                src/SplinePlace.cpp src/SplineSystem.cpp
                                src/SplineGen.cpp src/BridgeGen.cpp src/TramGen.cpp src/SandboxMath.cpp
                                src/RoadPrefab.cpp src/PrefabSystem.cpp src/AnimGraph.cpp
                                src/ProjectIO.cpp src/GameSettings.cpp
                                src/SceneGraph.cpp src/Selection.cpp
                                src/ModelLibrary.cpp src/Component.cpp
                                src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                                src/PropertyMeta.cpp src/MultiShot.cpp)
target_compile_definitions(splineplacecheck PRIVATE FITZEL_PLAYER)
target_link_libraries(splineplacecheck PRIVATE fitzel imgui stb_headers
                                               nlohmann_json::nlohmann_json)

# bridgecheck -- every bridge preset built over a synthetic valley: faces wound
# to their normals, supports reaching the ground, deck colliders pitched up the
# climb, and the rule surviving a save/load. Pure geometry, no GL.
#   build/release/bin/bridgecheck.exe
add_executable(bridgecheck tools/bridgecheck.cpp src/BridgeGen.cpp src/SplineGen.cpp
                           src/TramGen.cpp src/Primitives.cpp)
target_link_libraries(bridgecheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# tramcheck -- a tram line: the track laid into a street (rails flush with the
# paving, no sleepers there, on ties off it; two tracks meeting in a stub at each
# end; the overhead wire where the pantograph reaches) and the trams driven on it
# (stops served, ends changed without a sideways jump, never into each other or
# into what stands on the track, slow through curves), their doors, and a
# figure getting on and riding along (TramCar in a physics world). No GL.
#   build/release/bin/tramcheck.exe
add_executable(tramcheck tools/tramcheck.cpp src/TramSim.cpp src/TramGen.cpp src/TramCar.cpp
                         src/SplineGen.cpp src/BridgeGen.cpp src/Primitives.cpp)
target_include_directories(tramcheck PRIVATE src)
target_link_libraries(tramcheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# gridcheck -- the starting grid: are the right craft in the right places?
# The grid is built in the half second between pressing start and the lights, it
# is different every race (the player's slot is drawn), and every way it can go
# wrong -- a rival on the player's slot, a small field spread over the whole grid,
# a marker's heading read off the wrong Euler component -- looks from the cockpit
# like one plausible grid. So it is counted rather than looked at. Measures
# against a plain centreline instead of a RoadSystem, so no GL, no window, no
# assets.
#   build/release/bin/gridcheck.exe
add_executable(gridcheck tools/gridcheck.cpp src/RaceGrid.cpp src/SandboxMath.cpp
                         src/Component.cpp src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                         src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(gridcheck PRIVATE fitzel glm::glm
                                        nlohmann_json::nlohmann_json)
target_compile_definitions(gridcheck PRIVATE FITZEL_PLAYER)

# camtexcheck -- what a camera sees, on a material (CameraTexture.hpp): drawn per
# camera and size, at most 30 a second, into the material's texture, the GL
# state put back, the link kept in a file. A real GL context; the scene pass is
# a clear to a known colour.
#   build/release/bin/camtexcheck.exe
add_executable(camtexcheck tools/camtexcheck.cpp src/CameraTexture.cpp src/SandboxMath.cpp
                           src/Component.cpp src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp
                           src/EditMeshSweep.cpp src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(camtexcheck PRIVATE fitzel glm::glm nlohmann_json::nlohmann_json)
target_compile_definitions(camtexcheck PRIVATE FITZEL_PLAYER)

# swingcheck -- things that hang and swing (Swing.hpp): still when left alone, the
# period of a pendulum, damping at its rate, a push's swing, the angle limit, the
# twist of an off-centre hit, the pivot kept. No GL, no physics world.
#   build/release/bin/swingcheck.exe
add_executable(swingcheck tools/swingcheck.cpp src/Swing.cpp src/SceneGraph.cpp src/Component.cpp
                          src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                          src/SandboxMath.cpp src/CameraPath.cpp src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(swingcheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# platformcheck -- things that move on their own (Platforms.hpp): the Mover's
# and the Spinner's clocks, and with a real physics world a lift lifting a
# crate, a turntable taking one round, a piston shoving one, the collider of
# a part going round under a turning Empty. No GL.
#   build/release/bin/platformcheck.exe
add_executable(platformcheck tools/platformcheck.cpp src/Platforms.cpp src/SceneGraph.cpp src/Component.cpp
                             src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                             src/SandboxMath.cpp src/CameraPath.cpp src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(platformcheck PRIVATE fitzel nlohmann_json::nlohmann_json)

# sailcheck -- canvas the wind moves (SailCloth.hpp), on a real ship: its
# sails split into pieces, each tied where it touches the rig, still where it
# is tied, moving most at its free edges, more in a gale than a breeze, and
# posed cheaply enough for every frame. No GL.
#   build/release/bin/sailcheck.exe [model.glb] [canvas part]
add_executable(sailcheck tools/sailcheck.cpp src/SailCloth.cpp)
target_link_libraries(sailcheck PRIVATE fitzel)

# shattercheck -- glass that breaks (Shatter.hpp): the pane found in a model's
# triangles (its back and edges, not its neighbour), the cracks covering it
# exactly, shards as solid as the pane, flying with the shot and lying flat
# where they land. No GL.
#   build/release/bin/shattercheck.exe
add_executable(shattercheck tools/shattercheck.cpp src/Shatter.cpp src/Modifiers.cpp
                            src/EditMeshModifiers.cpp src/MeshSimplify.cpp src/SceneGraph.cpp
                            src/ModelLibrary.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                            src/SandboxMath.cpp src/CameraPath.cpp src/Component.cpp src/Primitives.cpp
                            src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(shattercheck PRIVATE fitzel stb_headers nlohmann_json::nlohmann_json)

# decalcheck -- decals cut from the surfaces under them (Decals.hpp): the
# footprint on a floor, UVs, lift, facing and slope limits, a cut over an edge,
# receivers gathered from real entities (a dynamic body and another decal left
# out), the terrain's slope, one laid on the face a ray meets (the side of a
# tank the Procedural window cooked), a thrown hole's box, the engine's bullet
# hole. No GL.
#   build/release/bin/decalcheck.exe
add_executable(decalcheck tools/decalcheck.cpp src/Decals.cpp src/Modifiers.cpp
                          src/ProcGraph.cpp src/ProcExpr.cpp src/ProcNodes.cpp src/ProcNodesBuild.cpp
                          src/ProcNodesFurniture.cpp src/ProcNodesInterior.cpp src/HouseGen.cpp
                          src/ProcNoise.cpp src/ProcNodesRock.cpp src/ProcRockTex.cpp src/UvOps.cpp
                          src/ProcNodesSvg.cpp src/Svg.cpp src/PolyFill.cpp
                          src/EditMeshModifiers.cpp src/MeshSimplify.cpp src/SceneGraph.cpp
                          src/ModelLibrary.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                          src/SandboxMath.cpp src/CameraPath.cpp src/Component.cpp src/Primitives.cpp
                          src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(decalcheck PRIVATE fitzel stb_headers nlohmann_json::nlohmann_json)

# export3mfcheck -- the selection as a 3MF for a 3D printer (Export3mf.hpp):
# the right objects taken, every part closed and wound outward, the volumes of
# the shapes, the weld, Y up turned to Z up without a mirror, millimetres on the
# bed, the colours, and the zip read back. No GL (an imported model is checked
# in the editor through FITZEL_EXPORT_3MF).
#   build/linux/bin/export3mfcheck
add_executable(export3mfcheck tools/export3mfcheck.cpp src/Export3mf.cpp src/Export3mfWrite.cpp src/Modifiers.cpp
                              src/EditMeshModifiers.cpp src/MeshSimplify.cpp src/SceneGraph.cpp
                              src/ModelLibrary.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                              src/SandboxMath.cpp src/CameraPath.cpp src/Component.cpp src/Primitives.cpp
                              src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(export3mfcheck PRIVATE fitzel stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# usdcheck -- USD in and out (Usd.hpp, UsdLayer.hpp): the text parser's
# corners, both encodings written and read back field for field, LZ4 and the
# integer coding, composition (sublayers, references, payloads, variants,
# inherits, a binding inside a referenced asset), every xform op and shape by
# where its corners land, Z-up centimetres into Y-up metres, and an export as
# .usda/.usdc/.usdz loaded again. With files: what the reader makes of them.
# OpenUSD's own view of the same files: sandbox/tools/usdoracle.py in Blender.
#   build/linux/bin/usdcheck [file.usdz ...]
add_executable(usdcheck tools/usdcheck.cpp)
target_link_libraries(usdcheck PRIVATE fitzel tinyexr_dep)

# qrcheck -- QR codes (QrEncode.hpp) and the objects made of them (QrCode.hpp):
# the standard's numbers, every version at every level read back by a reader of
# its own (format, syndromes, text), the modules closed and not mirrored, the
# plate, saved and loaded, two closed parts through the 3MF export. With an out
# dir it writes the codes as PNGs for an outside reader (tools/qrdecode.py).
#   build/linux/bin/qrcheck [outdir]
add_executable(qrcheck tools/qrcheck.cpp src/QrEncode.cpp src/QrCode.cpp src/Export3mf.cpp src/Export3mfWrite.cpp src/Modifiers.cpp
                       src/EditMeshModifiers.cpp src/MeshSimplify.cpp src/SceneGraph.cpp
                       src/ModelLibrary.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                       src/SandboxMath.cpp src/CameraPath.cpp src/Component.cpp src/Primitives.cpp
                       src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(qrcheck PRIVATE fitzel stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# cardcheck -- cards (CardGen.hpp), their lettering (Lettering.hpp) and the
# outline filling under both (PolyFill.hpp): every glyph of several real fonts
# filled and closed, plate and relief closed with the right volumes, the text
# not mirrored, the code on the card read back, anchors, fit, frame and hole,
# saved and loaded, two closed parts through the 3MF export.
#   build/linux/bin/cardcheck [outdir]
add_executable(cardcheck tools/cardcheck.cpp src/CardGen.cpp src/Lettering.cpp src/PolyFill.cpp src/QrEncode.cpp
                         src/QrCode.cpp src/Export3mf.cpp src/Export3mfWrite.cpp src/Modifiers.cpp
                         src/EditMeshModifiers.cpp src/MeshSimplify.cpp src/SceneGraph.cpp
                         src/ModelLibrary.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                         src/SandboxMath.cpp src/CameraPath.cpp src/Component.cpp src/Primitives.cpp
                         src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(cardcheck PRIVATE fitzel stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# gridfinitycheck -- Gridfinity bins and baseplates (Gridfinity.hpp): closed
# solids whose sections never cross, volumes against the profile worked out by
# hand, the feet and holes where the standard puts them, a bin in a plate's
# cell and on another's lip measured from the meshes, saved and loaded, one
# closed part through the 3MF export. With an out dir: sections as PNGs, .3mf.
#   build/linux/bin/gridfinitycheck [outdir]
add_executable(gridfinitycheck tools/gridfinitycheck.cpp src/Gridfinity.cpp src/SolidBuild.cpp src/PolyFill.cpp src/Export3mf.cpp src/Export3mfWrite.cpp
                               src/Modifiers.cpp src/EditMeshModifiers.cpp src/MeshSimplify.cpp src/SceneGraph.cpp
                               src/ModelLibrary.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                               src/SandboxMath.cpp src/CameraPath.cpp src/Component.cpp src/Primitives.cpp
                               src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(gridfinitycheck PRIVATE fitzel stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# cadcheck -- parametric designs (CadDesign.hpp): expressions and units, the
# sketch solver (degrees of freedom, drags, redundant and contradicting
# constraints), regions of crossing and nested curves, and whole designs --
# extrusions, revolutions, holes, shells, patterns, mirrors, fillets, faces
# sketched on -- rebuilt after parameter and variant changes, every body a
# closed manifold of the volume worked out by hand, saved and loaded the same.
# With an out dir: a .3mf per design.
#   build/linux/bin/cadcheck [outdir]
add_executable(cadcheck tools/cadcheck.cpp src/CadExpr.cpp src/CadSketch.cpp src/CadSdf.cpp src/CadMesh.cpp src/PolyFill.cpp
                        src/CadDesign.cpp src/Export3mf.cpp src/Export3mfWrite.cpp
                        src/Modifiers.cpp src/EditMeshModifiers.cpp src/MeshSimplify.cpp src/SceneGraph.cpp
                        src/ModelLibrary.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                        src/SandboxMath.cpp src/CameraPath.cpp src/Component.cpp src/Primitives.cpp
                        src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(cadcheck PRIVATE fitzel stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# cadpanelcheck (sandbox/tools/cadpanelcheck.cpp): the Parametric design window
# driven by mouse and key events -- a face picked in the 3D view, a sketch on it,
# a rectangle, a dimension typed as a new parameter, an inferred horizontal, a
# circle, a fillet, a drag, a delete, a cut through the block measured, undo in
# the scene followed -- and a picture of it.
#   cd build/linux/bin && ./cadpanelcheck out.png
add_executable(cadpanelcheck tools/cadpanelcheck.cpp src/CadPanel.cpp src/CadSketchView.cpp src/CadIcons.cpp src/Pictogram.cpp
                             src/CadExpr.cpp src/Selection.cpp
                             src/CadSketch.cpp src/CadSdf.cpp src/CadMesh.cpp src/CadDesign.cpp src/PolyFill.cpp
                             src/Export3mf.cpp src/Export3mfWrite.cpp src/UiStyle.cpp
                             src/Modifiers.cpp src/EditMeshModifiers.cpp src/MeshSimplify.cpp src/SceneGraph.cpp
                             src/ModelLibrary.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                             src/SandboxMath.cpp src/CameraPath.cpp src/Component.cpp src/Primitives.cpp
                             src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(cadpanelcheck PRIVATE fitzel imgui stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# cableholdercheck -- cable holders (CableHolder.hpp): combs, desk clips, trays,
# hooks and winders in many settings, closed (labels too) with sections that
# never cross, and measured from the meshes -- seats and necks, the clip's gap,
# the tray's inside, the hook's screw holes, the winder's notches; saved and
# loaded, two closed parts through the 3MF export. With an out dir: PNGs, .3mf.
#   build/linux/bin/cableholdercheck [outdir]
add_executable(cableholdercheck tools/cableholdercheck.cpp src/CableHolder.cpp src/SolidBuild.cpp src/Lettering.cpp
                                src/PolyFill.cpp src/Export3mf.cpp src/Export3mfWrite.cpp src/Modifiers.cpp src/EditMeshModifiers.cpp
                                src/MeshSimplify.cpp src/SceneGraph.cpp src/ModelLibrary.cpp src/EditMesh.cpp
                                src/EditMeshTools.cpp src/EditMeshSweep.cpp src/SandboxMath.cpp src/CameraPath.cpp
                                src/Component.cpp src/Primitives.cpp src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(cableholdercheck PRIVATE fitzel stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# penholdercheck -- pen holders (PenHolder.hpp): honeycombs round and in rows
# in many settings, closed with sections that never cross, and measured from
# the mesh -- cells as wide as the pen and its play and narrower than a coin on
# edge, open to the desk through every cell, the drains and the pencil's point
# above the desk, a top of wall edges, hollow under the funnels, no overhang
# past 45 degrees; saved and loaded, one closed part through the 3MF export.
#   build/linux/bin/penholdercheck [outdir]
add_executable(penholdercheck tools/penholdercheck.cpp src/PenHolder.cpp src/SolidBuild.cpp
                              src/PolyFill.cpp src/Export3mf.cpp src/Export3mfWrite.cpp src/Modifiers.cpp src/EditMeshModifiers.cpp
                              src/MeshSimplify.cpp src/SceneGraph.cpp src/ModelLibrary.cpp src/EditMesh.cpp
                              src/EditMeshTools.cpp src/EditMeshSweep.cpp src/SandboxMath.cpp src/CameraPath.cpp
                              src/Component.cpp src/Primitives.cpp src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(penholdercheck PRIVATE fitzel stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# spiderwebcheck -- spider webs (SpiderWeb.hpp): round, framed and corner webs
# in many settings and over many seeds, closed and one piece with sections that
# never cross (no thread over another), measured from the mesh -- every face
# level or upright, the bottom as large as the top, as thick as asked, holes a
# millimetre across at least; the same seed the same web; saved and loaded, one
# closed part through the 3MF export. With an out dir: PNGs from above, .3mf.
#   build/linux/bin/spiderwebcheck [outdir]
add_executable(spiderwebcheck tools/spiderwebcheck.cpp src/SpiderWeb.cpp src/SolidBuild.cpp
                              src/PolyFill.cpp src/Export3mf.cpp src/Export3mfWrite.cpp src/Modifiers.cpp src/EditMeshModifiers.cpp
                              src/MeshSimplify.cpp src/SceneGraph.cpp src/ModelLibrary.cpp src/EditMesh.cpp
                              src/EditMeshTools.cpp src/EditMeshSweep.cpp src/SandboxMath.cpp src/CameraPath.cpp
                              src/Component.cpp src/Primitives.cpp src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(spiderwebcheck PRIVATE fitzel stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# winterstencilcheck -- winter stencils (WinterStencil.hpp): round, rectangular
# and arched ones in many settings and over many seeds, closed and one piece
# (nothing floats), sections that never cross, every face level or upright with
# the bottom as large as the top, as thick as asked, every opening 0.8 mm across
# at the least; the same seed the same stencil; saved and loaded, one closed part
# through the 3MF export. With an out dir: PNGs from above, .3mf.
#   build/linux/bin/winterstencilcheck [outdir]
add_executable(winterstencilcheck tools/winterstencilcheck.cpp src/WinterStencil.cpp src/SolidBuild.cpp
                                  src/PolyFill.cpp src/Export3mf.cpp src/Export3mfWrite.cpp src/Modifiers.cpp src/EditMeshModifiers.cpp
                                  src/MeshSimplify.cpp src/SceneGraph.cpp src/ModelLibrary.cpp src/EditMesh.cpp
                                  src/EditMeshTools.cpp src/EditMeshSweep.cpp src/SandboxMath.cpp src/CameraPath.cpp
                                  src/Component.cpp src/Primitives.cpp src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(winterstencilcheck PRIVATE fitzel stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# terrainmodelcheck -- terrain models (TerrainModel.hpp): reliefs and terraces
# of made-up landscapes and a heightmap image, every part closed with sections
# that never cross, the relief's ground at every sample as high as the land, the
# terraces' tops where the contours say, north kept north, saved and loaded,
# through the 3MF export a closed part a slab. With an out dir: .3mf files.
#   build/linux/bin/terrainmodelcheck [outdir]
add_executable(terrainmodelcheck tools/terrainmodelcheck.cpp src/TerrainModel.cpp src/SolidBuild.cpp
                                 src/PolyFill.cpp src/Export3mf.cpp src/Export3mfWrite.cpp src/Modifiers.cpp src/EditMeshModifiers.cpp
                                 src/MeshSimplify.cpp src/SceneGraph.cpp src/ModelLibrary.cpp src/EditMesh.cpp
                                 src/EditMeshTools.cpp src/EditMeshSweep.cpp src/SandboxMath.cpp src/CameraPath.cpp
                                 src/Component.cpp src/Primitives.cpp src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(terrainmodelcheck PRIVATE fitzel stb_headers tinyexr_dep nlohmann_json::nlohmann_json)

# ikcheck -- inverse kinematics (LimbIK.hpp): the limbs found on four rigs'
# naming, a two-bone chain reaching its target with its bones' lengths kept,
# feet put on steps, into holes and onto slopes, hands sent to a point. A made-up
# skeleton, no GL.
#   build/release/bin/ikcheck.exe
add_executable(ikcheck tools/ikcheck.cpp src/LimbIK.cpp)
target_link_libraries(ikcheck PRIVATE fitzel glm::glm)

# springcheck -- spring bones (SpringBones.hpp): a made-up figure standing,
# turning and stopping -- what hangs on it lags behind the turn, swings back past
# and settles (or not, fully damped), never past its largest angle; a teleport
# starts it over; a chain swings parent first. No GL.
#   build/release/bin/springcheck.exe
add_executable(springcheck tools/springcheck.cpp src/SpringBones.cpp src/LimbIK.cpp)
target_link_libraries(springcheck PRIVATE fitzel glm::glm)

# pushcheck -- pushed limbs (BonePush.hpp): a made-up arm and leg struck at the
# hand, the forearm, the upper arm and the shin -- the joints that hold the
# struck bone give way, the far one the most, the ones below lag; it swings back
# past its pose and settles (or not, fully damped), never past its largest
# angle; weights, a bone no named joint holds, a push while the figure turns. No GL.
#   build/linux/bin/pushcheck
add_executable(pushcheck tools/pushcheck.cpp src/BonePush.cpp src/LimbIK.cpp)
target_link_libraries(pushcheck PRIVATE fitzel glm::glm)

# camcheck -- a camera bolted to a craft: does the eye actually sit in the seat?
# Runs the camera system in the frame ORDER the game runs it (sim writes the
# craft, cameras are placed, scene-graph resolve last) over frame times that
# jitter the way vsync'd ones do, and measures the gap between where the eye was
# put and where the seat ended up. That gap is the one the cockpit view lives or
# dies on, it is worth metres at racing speed, and it reads on screen as the
# CRAFT juddering -- so it cannot be found by looking, only by measuring. No GL,
# no window, no assets.
#   build/release/bin/camcheck.exe
add_executable(camcheck tools/camcheck.cpp src/CameraSystem.cpp src/SceneGraph.cpp
                        src/SandboxMath.cpp src/Component.cpp src/Primitives.cpp
                        src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(camcheck PRIVATE fitzel imgui glm::glm
                                       nlohmann_json::nlohmann_json)
target_compile_definitions(camcheck PRIVATE FITZEL_PLAYER)

# collidecheck (sandbox/tools/collidecheck.cpp): does a modelled mesh collide as
# the shape that is drawn? Drops balls on an L-shaped mesh -- one over the notch
# lands in it only if the collider is the mesh itself, not a hull or a box --
# plus a made-editable ramp and plane, and a dynamic mesh on a floor. Static
# imported models and model groups the same way (a trough, a doorway). No GL.
#   build/release/bin/collidecheck.exe
add_executable(collidecheck tools/collidecheck.cpp src/PhysicsShapes.cpp src/MeshQuery.cpp src/SceneGraph.cpp
                            src/EditMeshModifiers.cpp src/Modifiers.cpp src/MeshSimplify.cpp
                            src/SandboxMath.cpp src/Component.cpp src/Primitives.cpp
                            src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                            src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(collidecheck PRIVATE fitzel imgui glm::glm
                                           nlohmann_json::nlohmann_json)
target_compile_definitions(collidecheck PRIVATE FITZEL_PLAYER)

# streamcheck (sandbox/tools/streamcheck.cpp): how long until the terrain is back
# after a run of rebuilds -- what dragging a terrain slider in the Inspector does.
# Drives the real TerrainStreamer with a hidden GL context (chunks are uploaded).
#   build/release/bin/streamcheck.exe
add_executable(streamcheck tools/streamcheck.cpp)
target_link_libraries(streamcheck PRIVATE fitzel glfw glm::glm)

# The sky look (sandbox/tools/skycheck.cpp): renders sky.vert/sky.frag on its own
# into an offscreen buffer, from a camera pointed where the clouds actually are,
# and writes the frames out as PNGs. Not a test -- nothing passes or fails. The
# sky is the one thing in the engine nobody can get a plain look at while working
# on it (behind the panels, above the default pitch, under the fog), so every
# change to it was previously made by reasoning about noise and hoping.
#   build/release/bin/skycheck.exe <outDir> sandbox/assets/shaders
add_executable(skycheck tools/skycheck.cpp src/WeatherPreset.cpp src/SkyLayers.cpp)
target_link_libraries(skycheck PRIVATE fitzel glfw glm::glm
                                        stb_headers nlohmann_json::nlohmann_json)

# The fog look (sandbox/tools/fogcheck.cpp): the same idea as skycheck, one layer
# down. Marches volfog.frag at FULL resolution against a synthetic depth buffer
# and writes the frames out. Volumetric fog is the hardest thing here to get a
# plain look at -- half-res, tent-blurred, under bloom and the tonemapper, mixed
# with the closed-form haze, and only visible from inside the volume -- so a
# density field that is wrong for arithmetic reasons had nowhere to be caught.
# Shares FogNoise.cpp with the engine on purpose: a check that bakes its own copy
# of the noise is wrong in the way that looks right.
#   build/release/bin/fogcheck.exe <outDir> sandbox/assets/shaders
add_executable(fogcheck tools/fogcheck.cpp src/FogNoise.cpp)
target_link_libraries(fogcheck PRIVATE fitzel glm::glm stb_headers)

# The lake look (sandbox/tools/watercheck.cpp): water.vert + water.frag over a
# known sky, tree line and bed, from the eye, a jetty and the editor's height,
# dry and in the rain. Rain on open water only shows from close up and through a
# reflection, so "the rain does nothing to the lake" had nowhere to be looked at.
#   build/release/bin/watercheck.exe <outDir> sandbox/assets/shaders
add_executable(watercheck tools/watercheck.cpp src/Ocean.cpp src/WaveSim.cpp src/OceanRenderer.cpp src/ShoreMap.cpp)
target_link_libraries(watercheck PRIVATE fitzel glfw glm::glm stb_headers)

# The path-tracer check (sandbox/tools/pathcheck.cpp): renders scenes whose
# answer is known in advance -- a white furnace that must come back at radiance
# 1, a shadow whose position is arithmetic, the same frame twice from one seed --
# and exits non-zero when one of them is wrong. A renderer is the worst kind of
# code to judge by eye: every wrong answer still produces a picture, and one that
# is 8% too bright or missing a bounce looks exactly like one that is right.
# tracecheck: the path-traced viewport's state machine, driven with a clock the
# test owns. Needs the editor-only preview and everything under it.
add_executable(tracecheck tools/tracecheck.cpp
                          src/ViewportTrace.cpp src/GpuTrace.cpp
                          src/PathTrace.cpp src/TraceFunc.cpp src/TraceShapes.cpp src/PathTraceCapture.cpp
                          src/GrassTrace.cpp src/Ecology.cpp src/SandboxMath.cpp)
target_link_libraries(tracecheck PRIVATE fitzel imgui glfw
                                         glm::glm stb_headers)

# gpucheck: the GPU tracer against the CPU one, on the same frames. Needs a
# context (4.3), which it opens for itself and skips politely without.
add_executable(gpucheck tools/gpucheck.cpp src/GpuTrace.cpp src/PathTrace.cpp src/TraceFunc.cpp src/TraceShapes.cpp)
target_link_libraries(gpucheck PRIVATE fitzel glfw glm::glm
                                       stb_headers)

# upscalecheck: the Image editor's upscaler (Upscale.hpp, UpscaleJob.hpp) against
# PyTorch -- the same pieces of picture through Real-ESRGAN's networks here and
# in tools/upscale-oracle.py (spandrel; FITZEL_TORCH_PYTHON names a python that
# has it, a ComfyUI's venv does) -- plus its weight readers, tiling seams,
# alpha, tiling textures and the grain restore without it. Needs a 4.3 context.
#   build/linux/bin/upscalecheck [outDir] [--models dir] [--python exe]
add_executable(upscalecheck tools/upscalecheck.cpp src/Upscale.cpp src/ModelWeights.cpp src/UpscaleJob.cpp
                            src/ComfyUi.cpp src/NetSocket.cpp)
target_link_libraries(upscalecheck PRIVATE fitzel glfw glm::glm stb_headers nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(upscalecheck PRIVATE ws2_32)
endif()

# No GL: PathTrace.cpp is deliberately pure arithmetic, so this runs anywhere.
#   build/release/bin/pathcheck.exe [outDir]
add_executable(pathcheck tools/pathcheck.cpp src/PathTrace.cpp src/TraceFunc.cpp src/TraceShapes.cpp)
target_link_libraries(pathcheck PRIVATE glm::glm stb_headers)

# lightgridcheck: the baked light grid -- cubic cells under the probe budget,
# each probe's reach, a closed room staying dark through filling and smoothing,
# and the file (FGRID1 still loads). No window; the engine only for the linker.
#   build/linux/bin/lightgridcheck
add_executable(lightgridcheck tools/lightgridcheck.cpp src/LightGrid.cpp src/LightGridBake.cpp
                              src/PathTrace.cpp src/TraceFunc.cpp src/TraceShapes.cpp)
target_link_libraries(lightgridcheck PRIVATE fitzel glm::glm stb_headers)

# Strahl, the path tracer's scene language (Strahl.hpp): the command-line
# renderer and its check. No GL -- a scene script builds a pathtrace::Scene and
# the CPU tracer renders it. strahl defines the stb / tinyexr implementations
# itself (the editor gets them from the engine). --3mf meshes its solids for a
# 3D printer (StrahlPrint.hpp) through the editor's own 3MF writer.
#   build/release/bin/strahl scene.strahl [-o out.png] [-s samples] ...
#   build/release/bin/strahl scene.strahl --3mf out.3mf [--mm 100] [--cell 0.25]
set(STRAHL_SOURCES src/Strahl.hpp src/StrahlParse.cpp src/StrahlEval.cpp src/StrahlCompile.cpp
                   src/StrahlScene.cpp src/StrahlPrelude.cpp src/StrahlComplete.cpp
                   src/StrahlPrint.cpp src/TraceMesh.cpp src/Export3mfWrite.cpp
                   src/PovParse.cpp src/PovEmit.cpp src/PovQuery.cpp)
add_executable(strahl tools/strahl.cpp ${STRAHL_SOURCES}
                      src/PathTrace.cpp src/TraceFunc.cpp src/TraceShapes.cpp)
target_link_libraries(strahl PRIVATE glm::glm stb_headers tinyexr_dep)
# <fitzel/Version.hpp> for the 3MF's Application line, without the engine.
target_include_directories(strahl PRIVATE ${CMAKE_BINARY_DIR}/generated)
add_dependencies(strahl fitzel_version)
# strahlcheck: the language against known answers -- the interpreter and the
# compiled VM held against each other, exact shapes and CSG against arithmetic,
# every bundled example built. Exits non-zero.
#   build/release/bin/strahlcheck [outDir]
add_executable(strahlcheck tools/strahlcheck.cpp ${STRAHL_SOURCES}
                           src/PathTrace.cpp src/TraceFunc.cpp src/TraceShapes.cpp)
target_link_libraries(strahlcheck PRIVATE glm::glm stb_headers tinyexr_dep)
target_include_directories(strahlcheck PRIVATE ${CMAKE_BINARY_DIR}/generated)
add_dependencies(strahlcheck fitzel_version)

# grasscheck: the path tracer's grass -- the placement it shares with the
# streamer, and the blade it re-implements from grass.vert. Asserts on what has
# an answer and writes a picture for what does not. No GL either: the whole
# point of generating the field on the CPU is that it needs no context.
#   build/release/bin/grasscheck.exe [outDir]
add_executable(grasscheck tools/grasscheck.cpp src/GrassTrace.cpp src/Ecology.cpp
                          src/PathTrace.cpp src/TraceFunc.cpp src/TraceShapes.cpp src/SandboxMath.cpp)
target_link_libraries(grasscheck PRIVATE fitzel glm::glm stb_headers)

# The capture check (sandbox/tools/capturecheck.cpp): builds a small scene
# through the real engine types, submits it to a real Renderer, and harvests it
# exactly as the Render panel does -- then asserts on the things that have
# arithmetic answers. pathcheck proves the tracer computes light correctly;
# this proves it is handed the scene that was drawn. That is the half more
# likely to be quietly wrong, because a sheared normal, a texture read back
# upside down or a scale applied twice all still produce a picture.
# Needs a GL context: the geometry only exists inside the driver's buffers.
#   build/release/bin/capturecheck.exe [outDir]
add_executable(capturecheck tools/capturecheck.cpp
                            src/PathTrace.cpp src/TraceFunc.cpp src/TraceShapes.cpp src/PathTraceCapture.cpp)
target_link_libraries(capturecheck PRIVATE fitzel stb_headers)

# The icon check (sandbox/tools/iconcheck.cpp): runs a picture through the exact
# path "Export Game" uses -- build the .ico, patch a COPY of player.exe, then read
# the resources back the way the shell does. The exported icon is written into an
# already-linked exe, so nothing in the build can catch a resource directory
# Windows declines to read; the export reports success either way and the file
# shows the default sheet. Exits non-zero if Windows will not use the icon.
#   build/release/bin/iconcheck.exe [image] [exe]
# The sculpt check (sandbox/tools/sculptcheck.cpp): the proportional Pull tool
# writes the ground ABSOLUTELY -- the caller keeps its running total and hands
# over the difference -- so a gesture that wanders and comes back leaves the
# height it stopped at and nothing else. That contract lives half in the engine
# and half in the viewport loop, and a hill 30% too tall still looks like a hill,
# so it is measured rather than looked at. Pure arithmetic on a height field: no
# GL, no window, no assets.
# selcheck -- the selection's invariant (active object + set) under every
# operation, including the awkward ones: toggling the active object away, a set
# collapsing back to one, entities deleted out from under a stale selection.
# Nothing in the editor fails visibly when this breaks, so it is measured rather
# than looked at. Pure bookkeeping on a list: no GL, no window, no assets.
add_executable(selcheck tools/selcheck.cpp src/Selection.cpp src/Component.cpp
                        src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/PropertyMeta.cpp
                        src/MultiShot.cpp)
target_link_libraries(selcheck PRIVATE fitzel glm::glm nlohmann_json::nlohmann_json)
target_compile_definitions(selcheck PRIVATE FITZEL_PLAYER)

# areacheck -- the editor's area tree: a split keeps the area's editor and id
# in one half, a join hands the space to the right neighbour, and a layout read
# back from imgui.ini has the shape it was saved in. Each failure looks on
# screen like a panel that went missing. Pure bookkeeping: no GL, no ImGui.
add_executable(areacheck tools/areacheck.cpp src/AreaTree.cpp)

# animcheck -- keyframe tracks: that a property read comes back the same, that
# sampling lands where the arithmetic says, that a bool steps instead of ramping,
# that the ends of a clip clamp, and that a clip saved and reloaded still finds
# the same fields. A track resolves its property by id and string every time it
# plays, so a wrong lookup writes a plausible number somewhere plausible and a
# missing one does nothing at all -- neither of which looks like a bug on screen.
# Arithmetic and a lookup: no GL, no window, no assets.
add_executable(animcheck tools/animcheck.cpp src/AnimSystem.cpp src/Component.cpp
                         src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp src/PropertyMeta.cpp
                         src/MultiShot.cpp)
target_link_libraries(animcheck PRIVATE fitzel glm::glm nlohmann_json::nlohmann_json)
target_compile_definitions(animcheck PRIVATE FITZEL_PLAYER)

# seqcheck -- the sequencer: shots cutting on their boundaries (and an upper
# camera track overriding a lower one), animation strips posing from their own
# start, speed and offset, holding and looping, a split leaving the pose where
# it was, the fade curve, a sequence surviving save/load, and a recorded
# fly-camera path turned into a camera clip that looks the same way.
add_executable(seqcheck tools/seqcheck.cpp src/Sequencer.cpp src/AnimSystem.cpp src/Component.cpp
                        src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                        src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(seqcheck PRIVATE fitzel glm::glm nlohmann_json::nlohmann_json)
target_compile_definitions(seqcheck PRIVATE FITZEL_PLAYER)

# seqpanelcheck (sandbox/tools/seqpanelcheck.cpp): the Sequencer window driven
# with real ImGui mouse and key events -- strips dragged onto the frame grid and
# against their neighbours, across camera tracks, trimmed; a click on a lane
# moving the playhead, posing the scene and cutting the view; S, Del, Space.
#   build/release/bin/seqpanelcheck
#   build/release/bin/seqpanelcheck --png out.png    (a picture of the window)
add_executable(seqpanelcheck tools/seqpanelcheck.cpp src/SequencerPanel.cpp src/Sequencer.cpp
                             src/AnimSystem.cpp src/UiStyle.cpp src/Component.cpp
                             src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                             src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(seqpanelcheck PRIVATE fitzel imgui stb_headers glm::glm nlohmann_json::nlohmann_json)
target_compile_definitions(seqpanelcheck PRIVATE FITZEL_PLAYER)

# songpanelcheck (sandbox/tools/songpanelcheck.cpp): the Song Sequencer window
# driven with real ImGui mouse and key events -- a clip made by a double-click
# and drawn with the pencil, moved a bar, onto another track, copied with Ctrl,
# trimmed, split, deleted; notes added, drawn, moved, resized, their velocity
# painted; the loop range dragged in the ruler; undo and redo.
#   build/linux/bin/songpanelcheck
#   build/linux/bin/songpanelcheck --png out.png [--size WxH]   (a picture of the window)
add_executable(songpanelcheck tools/songpanelcheck.cpp src/SongPanel.cpp src/SongPianoRoll.cpp
                              src/UiStyle.cpp src/FolderDialog.cpp)
target_link_libraries(songpanelcheck PRIVATE fitzel imgui stb_headers glm::glm nlohmann_json::nlohmann_json)
target_compile_definitions(songpanelcheck PRIVATE FITZEL_PLAYER)

# videoseqcheck (sandbox/tools/videoseqcheck.cpp): the Video Sequencer's
# insides against files ffmpeg makes for it -- probes, frames forward, back and
# past the end, a frame of a film (in-point, speed, opacity, fades, dissolves,
# tracks over tracks, Fit/Fill, turned pictures, titles), the mixdown (fades,
# cross-fades, speed), split and ripple delete, the JSON, and exports to MP4,
# .fvid and WAV read back. Needs ffmpeg (exit 3 without).
#   build/linux/bin/videoseqcheck
#   build/linux/bin/videoseqcheck --bench   (a 1080p frame of three layers)
add_executable(videoseqcheck tools/videoseqcheck.cpp src/VideoSeq.cpp src/VideoSeqMedia.cpp src/VideoSeqRender.cpp
                             src/VideoImport.cpp src/ImageDoc.cpp src/ImageOps.cpp src/ImageFx.cpp src/ImagePsd.cpp src/ImageAvif.cpp)
target_link_libraries(videoseqcheck PRIVATE fitzel stb_headers glm::glm nlohmann_json::nlohmann_json fitzel_avif)
target_compile_definitions(videoseqcheck PRIVATE FITZEL_PLAYER)

# videoseqpanelcheck (sandbox/tools/videoseqpanelcheck.cpp): the Video
# Sequencer window driven with real ImGui mouse and key events -- media dragged
# from the bin onto a lane, clips moved, onto another track, Alt-copied, trimmed
# at both ends, faded by their corner, cut with S, deleted, undone; the ruler,
# I/O, a rubber band; a picture moved and sized in the viewer; Space; save,
# open, export. Needs ffmpeg and a display (a hidden window, for the textures).
#   build/linux/bin/videoseqpanelcheck
#   build/linux/bin/videoseqpanelcheck --png out.png [--size WxH]   (a picture of the window)
#   build/linux/bin/videoseqpanelcheck --demo <project dir>          (a demo film into a project)
add_executable(videoseqpanelcheck tools/videoseqpanelcheck.cpp src/VideoSeqPanel.cpp src/VideoSeqTimeline.cpp
                                  src/VideoSeq.cpp src/VideoSeqMedia.cpp src/VideoSeqRender.cpp src/VideoImport.cpp
                                  src/ImageDoc.cpp src/ImageOps.cpp src/ImageFx.cpp src/ImagePsd.cpp src/ImageAvif.cpp
                                  src/UiStyle.cpp src/FolderDialog.cpp)
target_link_libraries(videoseqpanelcheck PRIVATE fitzel imgui stb_headers glm::glm nlohmann_json::nlohmann_json fitzel_avif)
target_compile_definitions(videoseqpanelcheck PRIVATE FITZEL_PLAYER)

# seqaudiocheck -- a sequence's sound through a real output device with uneven
# frames (16..90 ms): no playing voice reseated, picture and sound within 60 ms.
# Needs an audio device (you hear a few seconds of tone), so it is not in the
# default check set.
#   build/release/bin/seqaudiocheck
add_executable(seqaudiocheck tools/seqaudiocheck.cpp src/Sequencer.cpp src/AnimSystem.cpp src/Component.cpp
                             src/Primitives.cpp src/EditMesh.cpp src/EditMeshTools.cpp src/EditMeshSweep.cpp
                             src/PropertyMeta.cpp src/MultiShot.cpp)
target_link_libraries(seqaudiocheck PRIVATE fitzel glm::glm nlohmann_json::nlohmann_json)
target_compile_definitions(seqaudiocheck PRIVATE FITZEL_PLAYER)

# graphcheck -- the animation state machine: triggers fired and consumed, Any
# State outranking a state's own arrow, exit time waiting for the clip and then
# letting go, ordering deciding between two ready arrows, and a graph saved and
# reloaded behaving identically. An FSM fails by SITTING somewhere, which looks
# exactly like a graph the author has not finished drawing.
add_executable(graphcheck tools/graphcheck.cpp src/AnimGraph.cpp)
target_link_libraries(graphcheck PRIVATE fitzel glm::glm nlohmann_json::nlohmann_json)

# oceancheck -- the open water measured: the wave height a wind raises against
# Pierson-Moskowitz, waves running with the wind, the height lookup against the
# surface it describes, the worker thread, the waves bodies make (rings, a wake,
# stability at full speed) and a box floated to the depth it was told to sit at.
add_executable(oceancheck tools/oceancheck.cpp src/Ocean.cpp src/WaveSim.cpp src/ShoreMap.cpp
                          src/SeaSpray.cpp src/SpraySystem.cpp)
target_link_libraries(oceancheck PRIVATE fitzel glm::glm)

# prefabpkgcheck -- a prefab exported as a .zip from one project and imported into
# another: does everything it needs arrive (models with their GUIDs, materials and
# their textures, scripts and what they name, sounds, MIDI, the prefabs it spawns,
# its animation graphs) while the engine's own content stays behind? And on the
# way in: a material the project already has is used rather than copied, a file
# whose name is taken comes in renamed with the prefab pointed at it, the same
# package twice changes nothing, a newer version replaces the old (kept as .bak),
# and a zip that would write outside the project is refused. Real files in a temp
# folder, no GL, no window.
#   build/release/bin/prefabpkgcheck.exe
add_executable(prefabpkgcheck tools/prefabpkgcheck.cpp src/PrefabPackage.cpp src/AnimGraph.cpp)
target_link_libraries(prefabpkgcheck PRIVATE fitzel tinyexr_dep glm::glm nlohmann_json::nlohmann_json)

add_executable(sculptcheck tools/sculptcheck.cpp)
target_link_libraries(sculptcheck PRIVATE fitzel glm::glm)

add_executable(iconcheck tools/iconcheck.cpp src/IconEmbed.cpp)
# stb_headers for the decode/resize IconEmbed does (the IMPLEMENTATION TU is in
# the engine, so the symbols arrive with fitzel); shell32 for ExtractIconEx,
# which is how the check asks the question the way Explorer asks it.
target_link_libraries(iconcheck PRIVATE fitzel stb_headers)
if(WIN32)
    target_link_libraries(iconcheck PRIVATE shell32)
endif()

# The archive tool (sandbox/tools/fpak.cpp): packs, lists and verifies the
# encrypted .fpak archives an export ships. Same pak/vfs code the player runs, so
# "fpak verify" answers the only question that matters before shipping one --
# does every file read back exactly as it went in.
#   build/release/bin/fpak.exe verify game.fpak <staging dir>
add_executable(fpak tools/fpak.cpp)
target_link_libraries(fpak PRIVATE fitzel)

# stalkerimport -- a S.T.A.L.K.E.R. level read out of the game's X-Ray .db
# archives (Clear Sky, Call of Pripyat, the Enhanced Editions) and written into a
# fitzel project: the level as a GLB of map cells with its textures, and a scene
# with the level's lights and a player start at the actor's spawn.
#   build/linux/bin/stalkerimport "<game folder>" --list
#   build/linux/bin/stalkerimport "<game folder>" l01_escape ~/Documents/Fitzel/zone
# The Lua a converted level runs (sandbox/stalker/*.lua) goes into the tool as
# byte arrays, written into the project on import; editing one re-runs cmake.
set(STALKER_LUA zone player world life)
set(_stalker_arrays "")
set(_stalker_entries "")
foreach(_n IN LISTS STALKER_LUA)
    set(_f "${CMAKE_CURRENT_SOURCE_DIR}/stalker/${_n}.lua")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_f}")
    file(READ "${_f}" _hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _bytes "${_hex}")
    string(APPEND _stalker_arrays "static const unsigned char k_${_n}[] = {${_bytes}};\n")
    string(APPEND _stalker_entries
           "        {\"${_n}.lua\", std::string(reinterpret_cast<const char*>(k_${_n}), sizeof(k_${_n}))},\n")
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/stalker_lua.cpp.in"
     "// Generated from sandbox/stalker/*.lua by sandbox/CMakeLists.txt.\n#include <map>\n#include <string>\n"
     "namespace stalker {\nnamespace {\n${_stalker_arrays}}\n"
     "const std::map<std::string, std::string>& luaScripts() {\n"
     "    static const std::map<std::string, std::string> s = {\n${_stalker_entries}    };\n    return s;\n}\n"
     "} // namespace stalker\n")
configure_file("${CMAKE_CURRENT_BINARY_DIR}/stalker_lua.cpp.in" "${CMAKE_CURRENT_BINARY_DIR}/stalker_lua.cpp" COPYONLY)
add_executable(stalkerimport tools/stalkerimport.cpp src/StalkerImport.cpp src/StalkerLife.cpp
                             src/XrLevel.cpp src/XrCharacter.cpp src/XrLtx.cpp src/XrArchive.cpp
                             src/DdsDecode.cpp "${CMAKE_CURRENT_BINARY_DIR}/stalker_lua.cpp")
target_link_libraries(stalkerimport PRIVATE fitzel nlohmann_json::nlohmann_json stb_headers)

# pakcheck -- a packed archive read back, then copies of it damaged one header
# field at a time (entry count, index offset and size, payload cut short, a
# forty-byte file): each must refuse to mount instead of terminating the process.
add_executable(pakcheck tools/pakcheck.cpp)
target_link_libraries(pakcheck PRIVATE fitzel)

# The tools that load or draw a project through ProjectIO / SceneSubmit read and
# apply materials' custom shaders (CustomShader.hpp), so they carry its sources.
foreach(t assistcheck autosavecheck editorcheck prefabeditcheck projectcheck
          splineplacecheck viewcheck)
    if(TARGET ${t})
        target_sources(${t} PRIVATE src/CustomShader.cpp src/ShaderGraph.cpp)
    endif()
endforeach()

# Shader assets + Lua scripts next to the executable, so relative paths resolve at
# runtime. This is a real build step keyed on the asset files themselves, not a
# POST_BUILD hook on the executables: a POST_BUILD only runs when the exe relinks,
# so editing a shader and rebuilding left the *old* shader sitting next to the
# binary and the change silently didn't show up. CONFIGURE_DEPENDS re-globs on
# build, so a newly added shader is picked up without re-running CMake by hand.
file(GLOB_RECURSE FITZEL_SANDBOX_ASSETS CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/assets/*
     ${CMAKE_CURRENT_SOURCE_DIR}/scripts/*)
file(GLOB_RECURSE FITZEL_STRAHL_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/strahl/*)
list(APPEND FITZEL_SANDBOX_ASSETS ${FITZEL_STRAHL_FILES})
set(FITZEL_ASSET_STAMP ${CMAKE_CURRENT_BINARY_DIR}/assets.stamp)
# Every header that defines a component (`typeId() const override`).
set(FITZEL_COMPONENT_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Component.hpp ${CMAKE_CURRENT_SOURCE_DIR}/src/HouseGen.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Modifiers.hpp ${CMAKE_CURRENT_SOURCE_DIR}/src/ProcGraph.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StairGen.hpp ${CMAKE_CURRENT_SOURCE_DIR}/src/StreetSign.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TownTraffic.hpp ${CMAKE_CURRENT_SOURCE_DIR}/src/QrCode.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CardGen.hpp ${CMAKE_CURRENT_SOURCE_DIR}/src/Gridfinity.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CableHolder.hpp ${CMAKE_CURRENT_SOURCE_DIR}/src/PenHolder.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SpiderWeb.hpp ${CMAKE_CURRENT_SOURCE_DIR}/src/WinterStencil.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TerrainModel.hpp ${CMAKE_CURRENT_SOURCE_DIR}/src/CadDesign.hpp)
add_custom_command(OUTPUT ${FITZEL_ASSET_STAMP}
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/assets
            $<TARGET_FILE_DIR:sandbox>/assets
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts
            $<TARGET_FILE_DIR:sandbox>/scripts
    # Strahl's library and examples (Strahl.hpp), beside the editor and the
    # strahl CLI rather than in assets/: "Export Game" ships assets/ wholesale,
    # and a game has no use for scene scripts of the tracer.
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/strahl
            $<TARGET_FILE_DIR:sandbox>/strahl-lib
    # Startup splash art. Kept in the repo's images/ folder (it's branding, not a
    # sandbox asset) but copied into assets/, which "Export Game" ships wholesale
    # -- so the exported player gets the same splash.
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/images/splash.png
            $<TARGET_FILE_DIR:sandbox>/assets/splash.png
    # Gamepad mappings (SDL_GameControllerDB, see Dependencies.cmake), read by
    # Input at startup. In assets/ so an exported game carries them too.
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${gamecontrollerdb_SOURCE_DIR}/gamecontrollerdb.txt
            $<TARGET_FILE_DIR:sandbox>/assets/gamecontrollerdb.txt
    # Third-party licence notices, next to the exe rather than inside assets/:
    # assets/ is packed into the encrypted archive on export, and a notice
    # nobody can open is not a notice. "Export Game" copies this file into the
    # exported folder for the same reason.
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/docs/third-party-licenses.md
            $<TARGET_FILE_DIR:sandbox>/third-party-licenses.md
    # The Lua reference, for Help -> Lua API. Beside the exe, not in assets/:
    # it is the editor's manual, not something a game ships.
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/docs/lua-scripting.md
            $<TARGET_FILE_DIR:sandbox>/lua-scripting.md
    # The Strahl reference, for Help -> Strahl Reference and F1 in the Strahl
    # window; strahlcheck holds it against the language.
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/docs/strahl.md
            $<TARGET_FILE_DIR:sandbox>/strahl.md
    # ...and the C# one, which the editors' AI help reads the API from.
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/docs/csharp-scripting.md
            $<TARGET_FILE_DIR:sandbox>/csharp-scripting.md
    # What the Assistant looks things up in (AssistantTools.cpp): the manuals,
    # and the headers whose comments say what each component does -- the one
    # description of them there is, so the model reads what the code says.
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:sandbox>/docs/components
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/README.md ${CMAKE_SOURCE_DIR}/docs/FEATURES.md
            ${CMAKE_SOURCE_DIR}/docs/editor.md ${CMAKE_SOURCE_DIR}/docs/assistant.md
            $<TARGET_FILE_DIR:sandbox>/docs
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${FITZEL_COMPONENT_HEADERS}
            $<TARGET_FILE_DIR:sandbox>/docs/components
    COMMAND ${CMAKE_COMMAND} -E touch ${FITZEL_ASSET_STAMP}
    DEPENDS ${FITZEL_SANDBOX_ASSETS} ${CMAKE_SOURCE_DIR}/images/splash.png
            ${gamecontrollerdb_SOURCE_DIR}/gamecontrollerdb.txt
            ${CMAKE_SOURCE_DIR}/docs/third-party-licenses.md
            ${CMAKE_SOURCE_DIR}/docs/lua-scripting.md
            ${CMAKE_SOURCE_DIR}/docs/strahl.md
            ${CMAKE_SOURCE_DIR}/docs/csharp-scripting.md
            ${CMAKE_SOURCE_DIR}/README.md ${CMAKE_SOURCE_DIR}/docs/FEATURES.md
            ${CMAKE_SOURCE_DIR}/docs/editor.md
            ${CMAKE_SOURCE_DIR}/docs/assistant.md ${FITZEL_COMPONENT_HEADERS}
    COMMENT "Copying sandbox assets")
add_custom_target(sandbox_assets ALL DEPENDS ${FITZEL_ASSET_STAMP})
# Both executables share one bin/ dir, so one copy serves both.
add_dependencies(sandbox sandbox_assets)
add_dependencies(player  sandbox_assets)

# The Image editor's upscaling networks (Real-ESRGAN's weights, fetched in
# Dependencies.cmake) beside the editor in upscale/ -- not in assets/, which
# "Export Game" ships wholesale. The editor and its checks share bin/.
if(FITZEL_UPSCALE_FILES)
    set(FITZEL_UPSCALE_STAMP ${CMAKE_CURRENT_BINARY_DIR}/upscale.stamp)
    add_custom_command(OUTPUT ${FITZEL_UPSCALE_STAMP}
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:sandbox>/upscale
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FITZEL_UPSCALE_FILES} $<TARGET_FILE_DIR:sandbox>/upscale
        COMMAND ${CMAKE_COMMAND} -E touch ${FITZEL_UPSCALE_STAMP}
        DEPENDS ${FITZEL_UPSCALE_FILES}
        COMMENT "Copying the upscaling networks")
    add_custom_target(upscale_models ALL DEPENDS ${FITZEL_UPSCALE_STAMP})
    add_dependencies(sandbox upscale_models)
    add_dependencies(upscalecheck upscale_models)
    add_dependencies(imagepanelcheck upscale_models)
endif()

# ffmpeg, sitting next to the editor. The video importer (VideoImport.cpp) runs
# it as a child process rather than linking libav*: ffmpeg has no CMake build, so
# linking it would mean a prebuilt binary blob or vcpkg -- either of which breaks
# the property that every dependency here is FetchContent'd and the whole thing
# builds from one .bat. As a separate program it is also outside the LGPL/GPL
# question entirely. VideoImport falls back to the PATH, so a build without it
# still works for anyone who has ffmpeg installed; only the copy is skipped.
find_program(FITZEL_FFMPEG ffmpeg)
if(FITZEL_FFMPEG)
    # Keyed on a stamp rather than on the copied exe: the destination is only
    # expressible as a generator expression, and those aren't allowed in OUTPUT.
    # Same shape as the asset copy above, for the same reason.
    set(FITZEL_FFMPEG_STAMP ${CMAKE_CURRENT_BINARY_DIR}/ffmpeg.stamp)
    add_custom_command(OUTPUT ${FITZEL_FFMPEG_STAMP}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FITZEL_FFMPEG}
                $<TARGET_FILE_DIR:sandbox>/ffmpeg${CMAKE_EXECUTABLE_SUFFIX}
        COMMAND ${CMAKE_COMMAND} -E touch ${FITZEL_FFMPEG_STAMP}
        DEPENDS ${FITZEL_FFMPEG}
        COMMENT "Copying ffmpeg next to the editor")
    # ffprobe beside it: the video sequencer asks it what a file is (it falls
    # back to picking apart `ffmpeg -i` when there is none).
    get_filename_component(FITZEL_FFMPEG_DIR ${FITZEL_FFMPEG} DIRECTORY)
    find_program(FITZEL_FFPROBE ffprobe HINTS ${FITZEL_FFMPEG_DIR})
    if(FITZEL_FFPROBE)
        add_custom_command(OUTPUT ${FITZEL_FFMPEG_STAMP} APPEND
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FITZEL_FFPROBE}
                    $<TARGET_FILE_DIR:sandbox>/ffprobe${CMAKE_EXECUTABLE_SUFFIX})
    endif()
    add_custom_target(sandbox_ffmpeg ALL DEPENDS ${FITZEL_FFMPEG_STAMP})
    add_dependencies(sandbox sandbox_ffmpeg)
else()
    message(STATUS
        "ffmpeg not found -- video import will look for it on the PATH instead. "
        "Install it (winget install Gyan.FFmpeg) and re-run CMake to have the "
        "build place a copy next to sandbox.exe.")
endif()

# Vulkan on macOS: the Mac has no Vulkan of its own, and its OpenGL (4.1, 16
# fragment samplers) cannot run the lit shader, so the editor and the player
# need MoltenVK. The loader (libvulkan.1.dylib), MoltenVK and a driver manifest
# that points at the MoltenVK beside it go next to the programs, where
# VulkanDevice.cpp looks first and build-pkg.sh packs them from -- with their
# licences. Taken from Homebrew (brew install molten-vk vulkan-loader) or the
# Vulkan SDK; the symlinks there are followed, so the real libraries are copied.
if(APPLE)
    set(FITZEL_VK_HINTS $ENV{HOMEBREW_PREFIX}/lib /opt/homebrew/lib /usr/local/lib $ENV{VULKAN_SDK}/lib)
    find_file(FITZEL_VK_LOADER  libvulkan.1.dylib HINTS ${FITZEL_VK_HINTS} NO_DEFAULT_PATH)
    find_file(FITZEL_VK_MOLTEN  libMoltenVK.dylib HINTS ${FITZEL_VK_HINTS} NO_DEFAULT_PATH)
    if(FITZEL_VK_LOADER AND FITZEL_VK_MOLTEN)
        file(REAL_PATH ${FITZEL_VK_LOADER} FITZEL_VK_LOADER_REAL)
        file(REAL_PATH ${FITZEL_VK_MOLTEN} FITZEL_VK_MOLTEN_REAL)
        # The manifest names the Vulkan version MoltenVK implements; Homebrew's
        # says which, else the version this MoltenVK is known to have.
        set(FITZEL_VK_API "1.4.0")
        get_filename_component(FITZEL_VK_MOLTEN_DIR ${FITZEL_VK_MOLTEN_REAL} DIRECTORY)
        foreach(icd ${FITZEL_VK_MOLTEN_DIR}/../etc/vulkan/icd.d/MoltenVK_icd.json
                    ${FITZEL_VK_MOLTEN_DIR}/../share/vulkan/icd.d/MoltenVK_icd.json)
            if(EXISTS ${icd})
                file(READ ${icd} FITZEL_VK_ICD_JSON)
                string(JSON FITZEL_VK_API ERROR_VARIABLE icd_err GET ${FITZEL_VK_ICD_JSON} ICD api_version)
                if(icd_err)
                    set(FITZEL_VK_API "1.4.0")
                endif()
                break()
            endif()
        endforeach()
        set(FITZEL_VK_ICD ${CMAKE_CURRENT_BINARY_DIR}/MoltenVK_icd.json)
        file(CONFIGURE OUTPUT ${FITZEL_VK_ICD} CONTENT [[{
    "file_format_version": "1.0.0",
    "ICD": {
        "library_path": "./libMoltenVK.dylib",
        "api_version": "@FITZEL_VK_API@",
        "is_portability_driver": true
    }
}
]] @ONLY)
        # Homebrew's files are read-only: removed first, or the copy over the
        # one an earlier build left would be refused.
        set(FITZEL_VK_STAMP ${CMAKE_CURRENT_BINARY_DIR}/vulkan.stamp)
        set(FITZEL_VK_DEPS ${FITZEL_VK_LOADER_REAL} ${FITZEL_VK_MOLTEN_REAL} ${FITZEL_VK_ICD})
        set(FITZEL_VK_COPY)
        foreach(pair "${FITZEL_VK_LOADER_REAL}|libvulkan.1.dylib"
                     "${FITZEL_VK_MOLTEN_REAL}|libMoltenVK.dylib"
                     "${FITZEL_VK_ICD}|MoltenVK_icd.json")
            string(REPLACE "|" ";" pair "${pair}")
            list(GET pair 0 src)
            list(GET pair 1 dst)
            list(APPEND FITZEL_VK_COPY
                COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_FILE_DIR:sandbox>/${dst}
                COMMAND ${CMAKE_COMMAND} -E copy ${src} $<TARGET_FILE_DIR:sandbox>/${dst})
        endforeach()
        # Licences: Homebrew keeps them in the keg, one folder above lib/.
        foreach(pair "${FITZEL_VK_MOLTEN_REAL}|MoltenVK-LICENSE.txt"
                     "${FITZEL_VK_LOADER_REAL}|Vulkan-Loader-LICENSE.txt")
            string(REPLACE "|" ";" pair "${pair}")
            list(GET pair 0 lib)
            list(GET pair 1 dst)
            get_filename_component(keg ${lib} DIRECTORY)
            get_filename_component(keg ${keg} DIRECTORY)
            unset(lic)
            foreach(name LICENSE.txt LICENSE LICENSE.md)
                if(NOT lic AND EXISTS ${keg}/${name})
                    set(lic ${keg}/${name})
                endif()
            endforeach()
            if(lic)
                list(APPEND FITZEL_VK_DEPS ${lic})
                list(APPEND FITZEL_VK_COPY
                    COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_FILE_DIR:sandbox>/${dst}
                    COMMAND ${CMAKE_COMMAND} -E copy ${lic} $<TARGET_FILE_DIR:sandbox>/${dst})
            else()
                message(WARNING "No licence found beside ${lib} -- ${dst} is not placed beside the programs")
            endif()
        endforeach()
        add_custom_command(OUTPUT ${FITZEL_VK_STAMP}
            ${FITZEL_VK_COPY}
            COMMAND ${CMAKE_COMMAND} -E touch ${FITZEL_VK_STAMP}
            DEPENDS ${FITZEL_VK_DEPS}
            COMMENT "Copying MoltenVK and the Vulkan loader next to the programs")
        add_custom_target(sandbox_vulkan ALL DEPENDS ${FITZEL_VK_STAMP})
        add_dependencies(sandbox sandbox_vulkan)
        add_dependencies(player sandbox_vulkan)
    else()
        message(WARNING
            "MoltenVK or the Vulkan loader not found -- the editor will fall back to "
            "OpenGL 4.1, which cannot run the lit shader. "
            "brew install molten-vk vulkan-loader, then re-run CMake.")
    endif()
endif()

# The video importer reads back the JPEG frames ffmpeg wrote to check their size
# (VideoImport.cpp). Headers only -- the STB_IMAGE_IMPLEMENTATION TU lives in the
# engine, so the symbols come in with fitzel.
target_link_libraries(sandbox PRIVATE stb_headers)

# Native folder-picker (IFileOpenDialog) needs COM + the shell on Windows. Only
# the editor uses it (FolderDialog.cpp, and UserDir.cpp for the Documents
# folder); the player has no file dialogs.
# psapi is for the Performance window's working-set figure and applies to both.
if(WIN32)
    target_link_libraries(sandbox PRIVATE ole32 shell32)
    target_link_libraries(sandbox PRIVATE psapi)
    target_link_libraries(player  PRIVATE psapi)
endif()

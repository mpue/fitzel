# Fetches all third-party dependencies at configure time so the project is
# self-contained and portable -- no system-wide installs required.
include(FetchContent)

# Keep dependencies quiet and reproducible.
set(FETCHCONTENT_QUIET OFF)

# --- GLFW: windowing, input and the OpenGL context -------------------------
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.4
    GIT_SHALLOW    ON
    # glfwGetWaylandWindowOutputMonitor: which screen a Wayland window is on,
    # so fullscreen lands there and not on GLFW's "primary" (the first output
    # the compositor happened to announce). See fitzel::Window::setFullscreen.
    PATCH_COMMAND  ${CMAKE_COMMAND}
                   -DPATCH=${CMAKE_CURRENT_LIST_DIR}/patches/glfw-wayland-window-monitor.patch
                   -P ${CMAKE_CURRENT_LIST_DIR}/ApplyPatch.cmake
    # The cursor's animation timer put the arrow back on a hidden/disabled
    # cursor every few frames: mouse-look on Wayland with the pointer showing.
    COMMAND        ${CMAKE_COMMAND}
                   -DPATCH=${CMAKE_CURRENT_LIST_DIR}/patches/glfw-wayland-hidden-cursor.patch
                   -P ${CMAKE_CURRENT_LIST_DIR}/ApplyPatch.cmake
)
set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)

# --- GLM: header-only math library -----------------------------------------
FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.1
    GIT_SHALLOW    ON
)

# --- GLAD2: OpenGL function loader (generated at configure time) ------------
FetchContent_Declare(
    glad
    GIT_REPOSITORY https://github.com/Dav1dde/glad.git
    GIT_TAG        v2.0.8
    GIT_SHALLOW    ON
    SOURCE_SUBDIR  cmake
)

# --- Vulkan: the second rhi backend (engine/src/rhi/vk) ------------------------
# Desktop only, and nothing of it is linked: volk loads the Vulkan loader the
# system has (libvulkan / vulkan-1.dll) at run time, so a machine without one
# still runs the OpenGL backend. glslang turns the engine's GLSL into SPIR-V at
# load time, SPIRV-Reflect reads back what the compiler laid out, and VMA hands
# out device memory. One SDK release for all the Khronos pieces, so they agree
# (written out in each GIT_TAG: tools/collect-licenses.py reads them from here).
option(FITZEL_VULKAN "Build the Vulkan rhi backend" ON)
if(EMSCRIPTEN)
    set(FITZEL_VULKAN OFF CACHE BOOL "" FORCE)
endif()
if(FITZEL_VULKAN)
    FetchContent_Declare(
        vulkan_headers
        GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
        GIT_TAG        vulkan-sdk-1.4.357.0
        GIT_SHALLOW    ON
    )
    FetchContent_Declare(
        volk
        GIT_REPOSITORY https://github.com/zeux/volk.git
        GIT_TAG        vulkan-sdk-1.4.357.0
        GIT_SHALLOW    ON
    )
    FetchContent_Declare(
        glslang
        GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git
        GIT_TAG        vulkan-sdk-1.4.357.0
        GIT_SHALLOW    ON
    )
    FetchContent_Declare(
        spirv_reflect
        GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Reflect.git
        GIT_TAG        vulkan-sdk-1.4.357.0
        GIT_SHALLOW    ON
    )
    FetchContent_Declare(
        vma
        GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
        GIT_TAG        v3.3.0
        GIT_SHALLOW    ON
    )
    # glslang: the compiler library only -- no optimizer (it would pull in
    # SPIRV-Tools), no HLSL, no command-line tools, no tests.
    set(ENABLE_OPT                OFF CACHE BOOL "" FORCE)
    set(ENABLE_HLSL               OFF CACHE BOOL "" FORCE)
    set(ENABLE_GLSLANG_BINARIES   OFF CACHE BOOL "" FORCE)
    set(ENABLE_SPVREMAPPER        OFF CACHE BOOL "" FORCE)
    set(ENABLE_CTEST              OFF CACHE BOOL "" FORCE)
    set(GLSLANG_TESTS             OFF CACHE BOOL "" FORCE)
    set(GLSLANG_ENABLE_INSTALL    OFF CACHE BOOL "" FORCE)
    set(BUILD_EXTERNAL            OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(glslang)
    FetchContent_GetProperties(vulkan_headers)
    if(NOT vulkan_headers_POPULATED)
        FetchContent_Populate(vulkan_headers)
    endif()
    foreach(dep volk spirv_reflect vma)
        FetchContent_GetProperties(${dep})
        if(NOT ${dep}_POPULATED)
            FetchContent_Populate(${dep})
        endif()
    endforeach()

    # The headers, volk's loader and SPIRV-Reflect as one small library; VMA
    # is header-only (its implementation TU lives in engine/src/rhi/vk).
    add_library(fitzel_vulkan_deps STATIC
        ${volk_SOURCE_DIR}/volk.c
        ${spirv_reflect_SOURCE_DIR}/spirv_reflect.c)
    target_include_directories(fitzel_vulkan_deps PUBLIC
        ${vulkan_headers_SOURCE_DIR}/include
        ${volk_SOURCE_DIR}
        ${spirv_reflect_SOURCE_DIR}
        ${vma_SOURCE_DIR}/include)
    # volk declares the entry points itself; the headers must not.
    target_compile_definitions(fitzel_vulkan_deps PUBLIC VK_NO_PROTOTYPES)
    if(WIN32)
        target_compile_definitions(fitzel_vulkan_deps PUBLIC VK_USE_PLATFORM_WIN32_KHR)
    endif()
    target_link_libraries(fitzel_vulkan_deps PUBLIC ${CMAKE_DL_LIBS})
endif()

# The four dependencies below track branches upstream, not releases. They are
# pinned to commits here because a branch name means every CMake re-configure can
# silently swap the library under a build that changed nothing -- and this project
# has been bitten by exactly that: an imgui revision leaking GL_UNPACK_ROW_LENGTH
# turned into driver-level texture corruption and a crash that looked for all the
# world like a bug in our own upload path (see the notes in Texture.cpp).
#
# GIT_SHALLOW is off for these: a shallow clone can only fetch a branch or tag
# tip, not an arbitrary commit. Bumping one is a deliberate edit -- change the
# hash, rebuild, and if something breaks you know what did it.

# --- stb: single-header image loading --------------------------------------
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        2c980bb59875b0d32144a71867fbdebb2f77cd20 # master @ 2026-08-01
)

# --- Dear ImGui: immediate-mode debug UI -----------------------------------
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    # docking branch (the feature lives there, not on the release tags).
    GIT_TAG        035c87ef847e5b6188713a6009f383f633b6043d # docking @ 2026-08-05
    # GImGui->WindowIconHook: the editor's picture of a window in front of its
    # name, on the title bar and the dock tab (sandbox/src/WindowIcons.cpp).
    PATCH_COMMAND  ${CMAKE_COMMAND}
                   -DPATCH=${CMAKE_CURRENT_LIST_DIR}/patches/imgui-window-icons.patch
                   -P ${CMAKE_CURRENT_LIST_DIR}/ApplyPatch.cmake
)

# --- ImGuizmo: 3D transform gizmos for the editor viewport -----------------
FetchContent_Declare(
    imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
    GIT_TAG        5ab7676402ace03cdf930b2d972f59c7d03c6fa8 # master @ 2026-07-29
)

# --- ImGuiColorTextEdit: syntax-highlighting code editor (Lua script editor) -
FetchContent_Declare(
    imcolortextedit
    GIT_REPOSITORY https://github.com/BalazsJako/ImGuiColorTextEdit.git
    GIT_TAG        ca2f9f1462e3b60e56351bc466acda448c5ea50d # master @ 2025-11-24
)

# --- SDL_GameControllerDB: gamepad mappings for GLFW -----------------------
# GLFW's built-in table only knows the common pads, and on Linux a pad's GUID
# carries its firmware version -- an Xbox Elite 2 with a newer firmware than the
# table's is "not a gamepad" there. The community database (the same format;
# glfwUpdateGamepadMappings reads it) ships as assets/gamecontrollerdb.txt.
# A data file only: populated, never built.
FetchContent_Declare(
    gamecontrollerdb
    GIT_REPOSITORY https://github.com/mdqinc/SDL_GameControllerDB.git
    GIT_TAG        c1d5289a1f713b30a2c121e9fe6529d39360be0f # master @ 2026-10-07
)

# --- tinyexr: load OpenEXR (.exr) images (e.g. PBR normal maps) -------------
# We only need tinyexr's headers + bundled miniz (we build our own target
# below). tinyexr's own CMakeLists compiles with `-Weverything -Werror`, which
# breaks on recent clang (e.g. -Wpoison-system-directories on arm64). Point
# SOURCE_SUBDIR at a non-existent dir so MakeAvailable only populates the
# sources and never processes tinyexr's CMake target.
FetchContent_Declare(
    tinyexr
    GIT_REPOSITORY https://github.com/syoyo/tinyexr.git
    GIT_TAG        v1.0.8
    GIT_SHALLOW    ON
    SOURCE_SUBDIR  do-not-build
)

# --- miniaudio: single-header cross-platform audio playback ----------------
FetchContent_Declare(
    miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG        0.11.21
    GIT_SHALLOW    ON
)

# --- cgltf: single-header glTF / GLB loader ---------------------------------
FetchContent_Declare(
    cgltf
    GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
    GIT_TAG        v1.14
    GIT_SHALLOW    ON
)

# --- assimp: Collada (.dae) import, incl. skeletons + animations ------------
# Built lean: only the Collada importer, no exporters/tools/tests, static lib,
# bundled zlib. This is the heavy dependency (long first build) that gives
# robust .dae parsing with bones and animation clips.
FetchContent_Declare(
    assimp
    GIT_REPOSITORY https://github.com/assimp/assimp.git
    GIT_TAG        v5.4.3
    GIT_SHALLOW    ON
)
set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_COLLADA_IMPORTER         ON  CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_FBX_IMPORTER             ON  CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ALL_EXPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_NO_EXPORT            ON  CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_TESTS         OFF  CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ASSIMP_TOOLS  OFF  CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL             OFF  CACHE BOOL "" FORCE)
set(ASSIMP_WARNINGS_AS_ERRORS  OFF  CACHE BOOL "" FORCE)
# assimp's bundled zlib (zutil.h) redefines fdopen() to NULL on Apple because
# TargetConditionals.h always defines TARGET_OS_MAC=1 -- that macro predates the
# NeXT/OS X split and here it wrongly triggers the "classic Mac, no fdopen"
# path, which then clashes with the SDK's <stdio.h> and fails to compile on
# recent clang. macOS ships zlib in the SDK, so use the system copy there and
# keep the bundled build on Windows (which has no system zlib).
if(APPLE)
    set(ASSIMP_BUILD_ZLIB      OFF  CACHE BOOL "" FORCE)
else()
    set(ASSIMP_BUILD_ZLIB      ON   CACHE BOOL "" FORCE)
endif()
set(ASSIMP_BUILD_DRACO         OFF  CACHE BOOL "" FORCE)
set(ASSIMP_INJECT_DEBUG_POSTFIX OFF CACHE BOOL "" FORCE)

# --- Lua 5.4: entity scripting (plain C API, compiled from source) ----------
FetchContent_Declare(
    lua
    GIT_REPOSITORY https://github.com/lua/lua.git
    GIT_TAG        v5.4.7
    GIT_SHALLOW    ON
)

# --- nlohmann/json: header-only JSON for asset .meta files and (later) scenes -
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    ON
)
set(JSON_BuildTests OFF CACHE INTERNAL "")

# --- Jolt Physics: rigid-body dynamics (its CMake lives in the Build/ subdir) -
FetchContent_Declare(
    jolt
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG        v5.2.0
    GIT_SHALLOW    ON
    SOURCE_SUBDIR  Build
)
# Build only the library, and match our dynamic MSVC runtime (/MD); Jolt would
# otherwise default to the static runtime (/MT) and fail to link.
set(TARGET_UNIT_TESTS            OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD           OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST      OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES               OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER                OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS          OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)

set(TINYEXR_BUILD_SAMPLE OFF CACHE BOOL "" FORCE)
# assimp (and its bundled zlib) predate CMake 4's dropped <3.5 compatibility;
# allow their older cmake_minimum_required to still configure.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)
# Build assimp as a static lib with the dynamic MSVC runtime (/MD), matching the
# rest of the project (Jolt is configured the same way).
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
# On Emscripten there is no desktop GLFW to build and no GL loader to generate:
# the browser's WebGL2 entry points come from the runtime and GLFW from
# Emscripten's own port. Both are replaced by interface stand-ins further down.
if(EMSCRIPTEN)
    FetchContent_MakeAvailable(glm stb imgui tinyexr miniaudio cgltf lua nlohmann_json jolt assimp)
else()
    FetchContent_MakeAvailable(glfw glm glad stb imgui tinyexr miniaudio cgltf lua nlohmann_json jolt assimp)
endif()

# ImGuizmo: fetch the sources only (its own CMakeLists would clash with our imgui
# target), then compile ImGuizmo.cpp into the imgui library below.
FetchContent_GetProperties(imguizmo)
if(NOT imguizmo_POPULATED)
    FetchContent_Populate(imguizmo)
endif()

# ImGuiColorTextEdit: sources only (compiled into the imgui library below).
FetchContent_GetProperties(imcolortextedit)
if(NOT imcolortextedit_POPULATED)
    FetchContent_Populate(imcolortextedit)
endif()

# --- webview: the system's web view in a window (webplayer, Test in Browser) -
# Header only: webview.h carries the implementation for each platform's own
# engine -- WebKitGTK on Linux, WebView2 on Windows, WKWebView on macOS -- so
# no browser is built or shipped. Its own CMakeLists (checks, packaging, a
# shared library) is not wanted: sources only, like ImGuizmo.
if(NOT EMSCRIPTEN)
    FetchContent_Declare(
        webview
        GIT_REPOSITORY https://github.com/webview/webview.git
        GIT_TAG        0.12.0
        GIT_SHALLOW    ON
    )
    FetchContent_GetProperties(webview)
    if(NOT webview_POPULATED)
        FetchContent_Populate(webview)
    endif()
    # Windows: the WebView2 SDK's headers. webview.h brings its own loader for
    # the runtime every Windows 10/11 has, so no WebView2Loader.dll ships.
    if(WIN32)
        FetchContent_Declare(
            mswebview2
            URL https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.1150.38
        )
        FetchContent_GetProperties(mswebview2)
        if(NOT mswebview2_POPULATED)
            FetchContent_Populate(mswebview2)
        endif()
    endif()
endif()

# --- libavif + libaom: AVIF pictures in the Image editor -----------------------
# Opened and saved by the editor (sandbox/src/ImageAvif.cpp), not by any game,
# so the player never links it and the browser build has none. libavif reads
# and writes the container -- items, alpha, grids, rotation -- and turns YUV
# into RGBA; libaom is the AV1 codec under it, both ways, fetched and built by
# libavif's own LOCAL route at the version that release was tested with.
# libaom wants nasm or yasm for its x86 SIMD; without one it is built for a
# generic CPU, plain C -- slower, still about a second for a 2K picture. Its
# build runs Perl scripts: Windows finds the one Git for Windows carries, and a
# machine with no Perl at all builds the editor without AVIF (it says so).
# The target `fitzel_avif` is what users link: libavif and FITZEL_AVIF=1, or
# nothing.
add_library(fitzel_avif INTERFACE)
if(NOT EMSCRIPTEN)
    option(FITZEL_AVIF "Open and save AVIF pictures in the Image editor (libavif + libaom)" ON)
    set(_fzAvif ${FITZEL_AVIF})
    if(_fzAvif)
        find_package(Perl QUIET)
        if(NOT PERL_FOUND AND WIN32)
            find_package(Git QUIET)
            if(GIT_EXECUTABLE)
                get_filename_component(_fzGitDir ${GIT_EXECUTABLE} DIRECTORY)
                find_program(PERL_EXECUTABLE perl HINTS ${_fzGitDir}/../usr/bin ${_fzGitDir}/../../usr/bin)
                find_package(Perl QUIET)
            endif()
        endif()
        if(NOT PERL_FOUND)
            message(STATUS "Fitzel: no Perl found -- the Image editor is built without AVIF")
            set(_fzAvif OFF)
        endif()
    endif()
    if(_fzAvif)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x86|i[3-6]86)$")
            find_program(FITZEL_AOM_ASSEMBLER NAMES nasm yasm)
            if(NOT FITZEL_AOM_ASSEMBLER)
                message(STATUS "Fitzel: no nasm/yasm -- libaom (AVIF) built without its x86 assembly")
                set(AOM_TARGET_CPU generic CACHE STRING "libaom's CPU (generic: no nasm/yasm)" FORCE)
            elseif(AOM_TARGET_CPU STREQUAL "generic")
                unset(AOM_TARGET_CPU CACHE)   # an assembler turned up since: detect again
            endif()
        endif()
        FetchContent_Declare(
            libavif
            GIT_REPOSITORY https://github.com/AOMediaCodec/libavif.git
            GIT_TAG        v1.3.0
            GIT_SHALLOW    ON
        )
        set(AVIF_CODEC_AOM    LOCAL CACHE STRING "" FORCE)   # libaom v3.12.1, encoder and decoder
        set(AVIF_LIBYUV       OFF   CACHE STRING "" FORCE)   # its own YUV <-> RGB is enough for one picture
        set(AVIF_LIBSHARPYUV  OFF   CACHE STRING "" FORCE)
        set(AVIF_ZLIBPNG      OFF   CACHE STRING "" FORCE)   # only its command-line tools read PNG/JPEG
        set(AVIF_JPEG         OFF   CACHE STRING "" FORCE)
        set(AVIF_LIBXML2      OFF   CACHE STRING "" FORCE)
        set(AVIF_BUILD_APPS   OFF   CACHE BOOL "" FORCE)
        set(AVIF_BUILD_TESTS  OFF   CACHE BOOL "" FORCE)
        set(AVIF_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(libavif)
        target_link_libraries(fitzel_avif INTERFACE avif)
        target_compile_definitions(fitzel_avif INTERFACE FITZEL_AVIF=1)
    endif()
endif()

# SDL_GameControllerDB: the mapping file only (copied into assets/ by sandbox).
# No CMakeLists.txt in it, so MakeAvailable just populates.
FetchContent_MakeAvailable(gamecontrollerdb)

# --- Real-ESRGAN: the Image editor's upscaling networks ------------------------
# Weights only (BSD-3-Clause, Xintao Wang), exactly the files Real-ESRGAN
# publishes, checked by hash. Read by sandbox/src/ModelWeights.cpp and run by
# Upscale.cpp in the editor's own compute shaders -- no PyTorch, no inference
# library. The sandbox copies them beside the editor into upscale/, not into
# assets/: "Export Game" ships assets/ wholesale, and a game has no use for
# 95 MB of editor tooling. A file that cannot be had (offline) is a warning:
# the editor builds, and its Upscale dialog names what is missing.
#   x4plus          photos and textures (ESRGAN, 23 blocks)      67 MB
#   x4plus_anime_6B drawings, flat colour (ESRGAN, 6 blocks)     18 MB
#   general-x4v3    fast (Compact), + its weak-denoise twin for
#                   the dialog's Denoise strength                2 x 4.9 MB
option(FITZEL_UPSCALE_MODELS "Download Real-ESRGAN's weights for the Image editor's upscaler" ON)
set(FITZEL_UPSCALE_FILES "")
if(FITZEL_UPSCALE_MODELS)
    set(_esrgan_dir ${CMAKE_BINARY_DIR}/_deps/realesrgan)
    foreach(_entry
            "v0.1.0/RealESRGAN_x4plus.pth|4fa0d38905f75ac06eb49a7951b426670021be3018265fd191d2125df9d682f1"
            "v0.2.2.4/RealESRGAN_x4plus_anime_6B.pth|f872d837d3c90ed2e05227bed711af5671a6fd1c9f7d7e91c911a61f155e99da"
            "v0.2.5.0/realesr-general-x4v3.pth|8dc7edb9ac80ccdc30c3a5dca6616509367f05fbc184ad95b731f05bece96292"
            "v0.2.5.0/realesr-general-wdn-x4v3.pth|1641f8c4464b9f097c9fdda5589273713f67cf59f3d909e0bd688f0cee269dca")
        string(REPLACE "|" ";" _parts "${_entry}")
        list(GET _parts 0 _path)
        list(GET _parts 1 _hash)
        get_filename_component(_file ${_path} NAME)
        set(_dst ${_esrgan_dir}/${_file})
        set(_have "")
        if(EXISTS ${_dst})
            file(SHA256 ${_dst} _have)
        endif()
        if(NOT _have STREQUAL _hash)
            message(STATUS "Downloading ${_file} (Real-ESRGAN weights)")
            file(DOWNLOAD https://github.com/xinntao/Real-ESRGAN/releases/download/${_path} ${_dst}
                 EXPECTED_HASH SHA256=${_hash} STATUS _status)
            list(GET _status 0 _code)
            if(NOT _code EQUAL 0)
                file(REMOVE ${_dst})
                message(WARNING "${_file} could not be downloaded (${_status}) -- the Image editor's "
                                "upscaler goes without it")
                continue()
            endif()
        endif()
        list(APPEND FITZEL_UPSCALE_FILES ${_dst})
    endforeach()
endif()

# --- VST3: Steinberg's plugin interfaces, for plugins in the mixer --------------
# The interface headers only (MIT since 3.8), not the SDK: the host itself is
# engine/src/audio/Vst3Host.cpp. Fetched on every desktop platform; hosting is
# Linux for now (FITZEL_VST3) -- loading is dlopen and the plugin editors embed
# in an X11 window. Elsewhere the mixer simply finds no plugins.
if(NOT EMSCRIPTEN)
    FetchContent_Declare(
        vst3_pluginterfaces
        GIT_REPOSITORY https://github.com/steinbergmedia/vst3_pluginterfaces.git
        GIT_TAG        v3.8.1_build_84
        GIT_SHALLOW    ON
    )
    FetchContent_MakeAvailable(vst3_pluginterfaces)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT EMSCRIPTEN)
    option(FITZEL_VST3 "Host VST3 plugins as mixer inserts" ON)
else()
    set(FITZEL_VST3 OFF CACHE BOOL "Host VST3 plugins as mixer inserts" FORCE)
endif()
if(FITZEL_VST3)
    # The headers include each other as "pluginterfaces/...": a folder of that
    # name has to sit on the include path, so the checkout is linked in as one.
    set(_fzVst3Inc ${CMAKE_BINARY_DIR}/vst3-include)
    file(MAKE_DIRECTORY ${_fzVst3Inc})
    if(NOT EXISTS ${_fzVst3Inc}/pluginterfaces)
        file(CREATE_LINK ${vst3_pluginterfaces_SOURCE_DIR} ${_fzVst3Inc}/pluginterfaces SYMBOLIC)
    endif()
    # FUID and the reference counting helpers; the interface ids themselves are
    # defined in Vst3Host.cpp (INIT_CLASS_IID).
    add_library(vst3_pluginterfaces STATIC ${vst3_pluginterfaces_SOURCE_DIR}/base/funknown.cpp)
    target_include_directories(vst3_pluginterfaces PUBLIC ${_fzVst3Inc})
    set_target_properties(vst3_pluginterfaces PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# Generate a GLAD loader for OpenGL 4.3 Core. Produces the target `glad_gl_core_43`.
#
# The loader's version is a CEILING, not a requirement: it decides which entry
# points can be resolved, and glad reports per version which of them the driver
# actually gave it (GLAD_GL_VERSION_4_3). Everything the engine draws with is
# still 3.3 -- all 41 shaders are `#version 330 core` and the window asks for
# 3.3 when it cannot get more. 4.3 is here for what cannot be written without
# it: compute shaders and shader storage buffers, i.e. the GPU path tracer.
#
# On Emscripten both link names the engine expects stay, as interface targets:
# `glfw` carries the port's flag, `glad_gl_core_43` the WebGL2 link flags and a
# stand-in <glad/gl.h> (web/compat/include) that maps onto the GLES3 headers.
if(EMSCRIPTEN)
    # contrib.glfw3 (pongasoft/emscripten-glfw) rather than the built-in
    # -sUSE_GLFW=3: the built-in one stops at GLFW 3.2 and has no gamepads
    # (glfwGetGamepadState), no HiDPI and no canvas that follows the page.
    add_library(glfw INTERFACE)
    target_compile_options(glfw INTERFACE "--use-port=contrib.glfw3")
    target_link_options(glfw INTERFACE "--use-port=contrib.glfw3")

    add_library(glad_gl_core_43 INTERFACE)
    target_include_directories(glad_gl_core_43 INTERFACE
        ${CMAKE_SOURCE_DIR}/web/compat/include)
    target_link_options(glad_gl_core_43 INTERFACE
        "-sMAX_WEBGL_VERSION=2" "-sMIN_WEBGL_VERSION=2")
else()
    glad_add_library(glad_gl_core_43 REPRODUCIBLE API gl:core=4.3)
endif()

# Expose stb headers as an interface target (implementation TU lives in engine/).
add_library(stb_headers INTERFACE)
target_include_directories(stb_headers INTERFACE ${stb_SOURCE_DIR})

# tinyexr + its bundled miniz. The TINYEXR_IMPLEMENTATION TU lives in engine/.
add_library(tinyexr_dep STATIC ${tinyexr_SOURCE_DIR}/deps/miniz/miniz.c)
target_include_directories(tinyexr_dep PUBLIC
    ${tinyexr_SOURCE_DIR}
    ${tinyexr_SOURCE_DIR}/deps/miniz)

# miniaudio headers (the MINIAUDIO_IMPLEMENTATION TU lives in engine/).
add_library(miniaudio_dep INTERFACE)
target_include_directories(miniaudio_dep INTERFACE ${miniaudio_SOURCE_DIR})

# cgltf headers (the CGLTF_IMPLEMENTATION TU lives in engine/).
add_library(cgltf_dep INTERFACE)
target_include_directories(cgltf_dep INTERFACE ${cgltf_SOURCE_DIR})

# Lua static library (the repo ships no CMakeLists; compile its sources directly,
# excluding the standalone interpreter, the amalgam and the internal test file).
file(GLOB LUA_SOURCES ${lua_SOURCE_DIR}/*.c)
list(REMOVE_ITEM LUA_SOURCES
    ${lua_SOURCE_DIR}/lua.c
    ${lua_SOURCE_DIR}/onelua.c
    ${lua_SOURCE_DIR}/ltests.c)
add_library(lua_dep STATIC ${LUA_SOURCES})
target_include_directories(lua_dep PUBLIC ${lua_SOURCE_DIR})

# Build Dear ImGui (core + GLFW/OpenGL3 backends) as a static library. The
# OpenGL3 backend ships its own GL loader, so it doesn't clash with GLAD.
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
    ${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp        # 3D transform gizmos
    ${imcolortextedit_SOURCE_DIR}/TextEditor.cpp   # syntax-highlighting code editor
)
target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
    ${imguizmo_SOURCE_DIR}/src
    ${imcolortextedit_SOURCE_DIR}
)
target_link_libraries(imgui PUBLIC glfw)
# WebGL has no glDrawElementsBaseVertex, so the OpenGL3 backend cannot split a draw list
# past 64K vertices there (ImGuiBackendFlags_RendererHasVtxOffset is desktop GL only):
# with 16-bit indices a heavy HUD -- a game's LED signs, thousands of discs -- wraps round
# and draws streaks and nothing after them. WebGL 2 takes 32-bit indices as they are.
if(EMSCRIPTEN)
    target_compile_definitions(imgui PUBLIC "ImDrawIdx=unsigned int")
endif()

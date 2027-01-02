# Windows build (MSYS2 UCRT64 + GCC), included from the root CMakeLists.txt
# instead of the Linux/NixOS target graph, which hard-requires GTK, libnotify,
# X11 and POSIX process APIs.
#
# The port is staged (.roadmap/claude/18-Roadmap_Port_Windows-23112026.md).
# Every target defined here is one that compiles on Windows today; a stage
# adds targets here once its sources are ported. The installer
# (installer/windows) packages whatever of the release targets exist.
#
#   stage 1  core libraries + portable tests                 (this file)
#   stage 2  IlmeeePlayer (game runtime)                      (this file)
#   stage 3  editor: GameEngineSDL                             (this file)
#            todo: IlmeeeEngine/IlmeeeEditor DLLs + HandlerIlmeeeEngine
#   stage 4  IlmeeeHub                                         (this file)
#
# Layout of `cmake --install` (what the installer ships): a flat directory,
#   <prefix>/IlmeeePlayer.exe, <prefix>/*.dll, <prefix>/assets/...
# because Windows resolves DLLs from the executable's own folder.

message(STATUS "Ilmeee: Windows build (MSYS2/MinGW) - core, tests, IlmeeePlayer, IlmeeeHub, GameEngineSDL")

if(MSVC)
    message(FATAL_ERROR "MSVC is not supported: the engine targets Zig C++ (windows-gnu) or MSYS2 UCRT64 (MinGW GCC).")
endif()

set(ILMEEE_WIN_BIN_DIR .)
set(ILMEEE_WIN_ASSET_DIR assets)

# Fold the GCC runtime into every binary when building with MinGW g++ (Zig
# statically embeds libc++ on windows-gnu without GCC-only flags).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_link_options(-static-libgcc -static-libstdc++)
endif()
# Unicode Win32 API (W functions) for any code that includes Platform.hpp.
add_compile_definitions(UNICODE _UNICODE _WIN32_WINNT=0x0A00)

# res/resources.rc: app icon + manifest (UTF-8 code page, long paths) for
# every .exe. It names its files relative to the repo root.
enable_language(RC)
set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} -I${CMAKE_SOURCE_DIR}")

find_package(PkgConfig REQUIRED)

# Zig (Clang + libc++ + its own mingw-w64 headers) with MSYS2 libraries: every
# MSYS2 package (SDL3, OpenSSL, FFmpeg, ...) reports <prefix>/include, and as a
# plain -I that folder's mingw C headers (math.h, stdlib.h, ...) shadow
# libc++'s wrappers ("<cmath> tried including <math.h> but didn't find
# libc++'s <math.h>"). Treat it as a system dir (CMake then drops the -I) and
# search it only after the compiler's own headers.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    get_filename_component(_ilmeee_pc_bin "${PKG_CONFIG_EXECUTABLE}" DIRECTORY)
    get_filename_component(ILMEEE_MSYS_INCLUDE "${_ilmeee_pc_bin}/../include" ABSOLUTE)
    if(IS_DIRECTORY "${ILMEEE_MSYS_INCLUDE}")
        message(STATUS "Ilmeee: MSYS2 headers after the compiler's own: ${ILMEEE_MSYS_INCLUDE}")
        foreach(_lang C CXX)
            list(APPEND CMAKE_${_lang}_IMPLICIT_INCLUDE_DIRECTORIES "${ILMEEE_MSYS_INCLUDE}")
        endforeach()
        add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-idirafter${ILMEEE_MSYS_INCLUDE}>")
    endif()
endif()

pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
find_package(Vulkan REQUIRED)
find_package(glm REQUIRED)
find_package(Ktx REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
    libavformat libavcodec libavutil libswresample libswscale)
# Voice chat codec; optional (falls back to ADPCM, see VoiceCodec.hpp).
pkg_check_modules(OPUS IMPORTED_TARGET opus)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
find_path(STB_INCLUDE_DIRS NAMES stb/stb_image.h REQUIRED)

set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/vendor/imgui)
set(JSON_DIR ${CMAKE_SOURCE_DIR}/vendor/nlohmann)
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp
)

# ---- vendored libraries -----------------------------------------------------

add_library(ufbx STATIC ${CMAKE_SOURCE_DIR}/vendor/ufbx/ufbx.c)
target_include_directories(ufbx PUBLIC ${CMAKE_SOURCE_DIR}/vendor/ufbx)

add_library(ilmeee_gltf STATIC ${CMAKE_SOURCE_DIR}/src/cpp/core_engine/GltfModel.cpp)
target_include_directories(ilmeee_gltf PUBLIC ${CMAKE_SOURCE_DIR}/vendor/cgltf
    ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(ilmeee_gltf PUBLIC glm::glm)

add_library(stb_impl STATIC ${CMAKE_SOURCE_DIR}/vendor/stb_impl.c
    ${CMAKE_SOURCE_DIR}/vendor/stb_vorbis_impl.c)
target_include_directories(stb_impl PUBLIC ${STB_INCLUDE_DIRS})

# Same IXWebSocket setup as Linux (see the root CMakeLists.txt), with OpenSSL
# from MSYS2 for wss:// (realtime collab).
option(ILMEEE_NET_TLS "Build IXWebSocket with OpenSSL (wss:// for realtime collab)" ON)
set(ILMEEE_HAVE_TLS OFF)
if(ILMEEE_NET_TLS)
    find_package(OpenSSL QUIET)
    if(OPENSSL_FOUND)
        set(ILMEEE_HAVE_TLS ON)
    endif()
endif()
set(USE_TLS ${ILMEEE_HAVE_TLS} CACHE BOOL "" FORCE)
set(USE_OPEN_SSL ${ILMEEE_HAVE_TLS} CACHE BOOL "" FORCE)
set(USE_ZLIB OFF CACHE BOOL "" FORCE)
set(IXWEBSOCKET_INSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(vendor/ixwebsocket EXCLUDE_FROM_ALL)
unset(BUILD_SHARED_LIBS)
target_compile_options(ixwebsocket PRIVATE -w)

# Vendored Agent Client Protocol (dunkbing/acpp) — links against our vendored
# nlohmann/json.hpp so no external package is required.
if(NOT TARGET nlohmann_json::nlohmann_json)
    add_library(nlohmann_json_vendored INTERFACE)
    target_include_directories(nlohmann_json_vendored INTERFACE ${CMAKE_SOURCE_DIR}/vendor)
    add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json_vendored)
endif()
set(ACP_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ACP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(vendor/acpp EXCLUDE_FROM_ALL)
unset(BUILD_SHARED_LIBS)
target_compile_options(acp PRIVATE -w)

add_library(ilmeee_net STATIC
    src/cpp/core_engine/net/Message.cpp
    src/cpp/core_engine/net/MessageBus.cpp
    src/cpp/core_engine/net/LoopbackTransport.cpp
    src/cpp/core_engine/net/WsTransport.cpp
    src/cpp/core_engine/net/McpServer.cpp
    src/cpp/core_engine/net/AcpClient.cpp
    src/cpp/core_engine/net/CollabClient.cpp
    src/cpp/core_engine/net/ProjectSync.cpp
    src/cpp/core_engine/net/CollabFileSync.cpp
    src/cpp/core_engine/net/LanDiscovery.cpp
    src/cpp/core_engine/Process.cpp
    src/cpp/core_engine/CrashReporter.cpp
)
target_include_directories(ilmeee_net PUBLIC ${CMAKE_SOURCE_DIR}/include)
# iphlpapi: GetAdaptersAddresses (LAN discovery: interface netmasks).
target_link_libraries(ilmeee_net PRIVATE ixwebsocket acp::acp PUBLIC ws2_32 iphlpapi)
if(ILMEEE_HAVE_TLS)
    target_compile_definitions(ilmeee_net PRIVATE ILMEEE_NET_HAVE_TLS=1)
endif()

# ---- stage 1: portable tests (run in CI) ------------------------------------

set(ILMEEE_WINDOWS_TESTS
    TestNetProtocol TestWsTransport TestCollabClient TestProjectSync TestLanDiscovery TestMcpServer TestAcpClient
    TestVoiceChat
    TestSceneFormat TestGltf TestTransformMath TestPhysics TestCinematic TestMovementScripts TestProcess)

add_executable(TestProcess test/TestProcess.cpp)
target_link_libraries(TestProcess PRIVATE ilmeee_net)
add_executable(TestNetProtocol test/net/TestNetProtocol.cpp)
target_link_libraries(TestNetProtocol PRIVATE ilmeee_net)
add_executable(TestWsTransport test/net/TestWsTransport.cpp)
target_link_libraries(TestWsTransport PRIVATE ilmeee_net)
add_executable(TestCollabClient test/net/TestCollabClient.cpp)
target_link_libraries(TestCollabClient PRIVATE ilmeee_net glm::glm)
add_executable(TestVoiceChat test/TestVoiceChat.cpp src/cpp/core_engine/VoiceCodec.cpp)
target_include_directories(TestVoiceChat PRIVATE ${CMAKE_SOURCE_DIR}/include)
if(OPUS_FOUND)
    target_compile_definitions(TestVoiceChat PRIVATE ILMEEE_HAS_OPUS)
    target_link_libraries(TestVoiceChat PRIVATE PkgConfig::OPUS)
endif()
add_executable(TestProjectSync test/net/TestProjectSync.cpp)
target_link_libraries(TestProjectSync PRIVATE ilmeee_net)
add_executable(TestLanDiscovery test/net/TestLanDiscovery.cpp)
target_link_libraries(TestLanDiscovery PRIVATE ilmeee_net)
add_executable(TestMcpServer test/net/TestMcpServer.cpp)
target_link_libraries(TestMcpServer PRIVATE ilmeee_net ixwebsocket)
add_executable(TestAcpClient test/net/TestAcpClient.cpp)
target_link_libraries(TestAcpClient PRIVATE ilmeee_net acp::acp)
add_executable(TestSceneFormat test/TestSceneFormat.cpp)
target_link_libraries(TestSceneFormat PRIVATE glm::glm)
add_executable(TestGltf test/TestGltf.cpp)
target_link_libraries(TestGltf PRIVATE ilmeee_gltf)
add_executable(TestTransformMath test/TestTransformMath.cpp)
target_link_libraries(TestTransformMath PRIVATE glm::glm)
add_executable(TestPhysics test/TestPhysics.cpp src/cpp/core_engine/PhysicsWorld.cpp)
target_link_libraries(TestPhysics PRIVATE glm::glm)
add_executable(TestCinematic test/TestCinematic.cpp
    src/cpp/core_engine/Cinematic.cpp src/cpp/core_engine/SceneFlow.cpp)
target_link_libraries(TestCinematic PRIVATE glm::glm)
add_executable(TestMovementScripts test/TestMovementScripts.cpp
    src/cpp/core_engine/MovementScript.cpp)
target_link_libraries(TestMovementScripts PRIVATE glm::glm)
foreach(_t IN LISTS ILMEEE_WINDOWS_TESTS)
    target_include_directories(${_t} PRIVATE ${CMAKE_SOURCE_DIR}/include)
    # Tests run in the Release CI build, but several call the code under test
    # inside assert() (e.g. assert(server.Start(...))): keep assert alive.
    target_compile_options(${_t} PRIVATE -UNDEBUG)
endforeach()

# ---- stage 2: IlmeeePlayer (game runtime) -----------------------------------
# Same sources as the Linux target in the root CMakeLists.txt.

add_executable(IlmeeePlayer
    src/cpp/core_engine/WorldText.cpp
    src/cpp/core_engine/WorldTextRuntime.cpp
    src/cpp/core_engine/SkeletalAnimation.cpp
    src/cpp/core_engine/AnimationRuntime.cpp
    src/cpp/core_engine/CharacterAnimation.cpp
    src/cpp/core_engine/SpringBone.cpp
    src/cpp/core_engine/CharacterGenerator.cpp
    src/cpp/core_engine/CharacterSculpt.cpp
    src/cpp/core_engine/CharacterFaceFit.cpp
    src/cpp/core_engine/CharacterPaint.cpp src/cpp/core_engine/CharacterFaceShape.cpp
    src/cpp/core_engine/AnimationController.cpp
    src/cpp/core_engine/NativeScripts.cpp src/cpp/core_engine/NativeScriptScene.cpp
    src/cpp/core_engine/ParamFader.cpp
    src/cpp/core_engine/ScriptWorkspace.cpp
    src/cpp/player/PlayerMain.cpp
    res/resources.rc
    src/cpp/core_engine/AudioEngine.cpp
    src/cpp/core_engine/AudioFx.cpp
    src/cpp/core_engine/VideoDecoder.cpp
    src/cpp/core_engine/MediaHttp.cpp
    src/cpp/core_engine/MediaSystem.cpp
    src/cpp/core_engine/GameUI.cpp
    src/cpp/core_engine/DialogSystem.cpp
    src/cpp/core_engine/MovementScript.cpp
    src/cpp/core_engine/MovementRuntime.cpp
    src/cpp/core_engine/PhysicsWorld.cpp
    src/cpp/core_engine/PhysicsRuntime.cpp
    src/cpp/core_engine/UserMovementScripts.cpp
    src/cpp/core_engine/SceneLoader.cpp
    src/cpp/core_engine/Cinematic.cpp
    src/cpp/core_engine/SceneFlow.cpp
    src/cpp/core_engine/SceneRuntime.cpp
    src/cpp/core_engine/SceneRenderer.cpp
    src/cpp/core_engine/BloomPass.cpp
    src/cpp/core_engine/PostProcessPass.cpp
    src/cpp/core_engine/ParticleSystem.cpp
    src/cpp/core_engine/TextureManager.cpp
    src/cpp/core_engine/PMXLoader.cpp
    src/cpp/vulkan/VulkanBase.cpp
    src/cpp/vulkan/VulkanDiagnostics.cpp
    src/cpp/vulkan/VkTools.cpp
    ${IMGUI_SOURCES}
)
target_include_directories(IlmeeePlayer PRIVATE
    ${JSON_DIR}
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/include/vulkan
    ${STB_INCLUDE_DIRS}
)
target_compile_definitions(IlmeeePlayer PRIVATE ILMEEE_HAS_FFMPEG)
target_link_libraries(IlmeeePlayer PRIVATE
    PkgConfig::SDL3
    Vulkan::Vulkan
    KTX::ktx
    glm::glm
    ufbx
    ilmeee_gltf
    stb_impl
    PkgConfig::FFMPEG
    PkgConfig::CURL
    Threads::Threads
)
# VR (IlmeeePlayer --vr) needs the OpenXR loader; without it the player is
# built for the desktop only.
option(ILMEEE_XR "Build IlmeeePlayer with OpenXR when the loader is found" ON)
if(ILMEEE_XR)
    find_package(OpenXR CONFIG QUIET)
endif()
if(OpenXR_FOUND)
    message(STATUS "OpenXR: ${OpenXR_VERSION} - IlmeeePlayer supports --vr")
    target_sources(IlmeeePlayer PRIVATE src/cpp/xr/XrContext.cpp)
    target_compile_definitions(IlmeeePlayer PRIVATE ILMEEE_HAS_OPENXR)
    target_link_libraries(IlmeeePlayer PRIVATE OpenXR::openxr_loader)
else()
    message(STATUS "OpenXR: not used - IlmeeePlayer has no VR support")
endif()

# ---- stage 4 (early): IlmeeeHub (project launcher + online workspaces) ------
# SDL3 + OpenGL + ImGui, NFD's Win32 backend for the folder picker. Launches
# GameEngineSDL.exe next to it (editor port = stage 3; until then the Hub
# reports "editor binary not found" when opening a project).

find_package(OpenGL REQUIRED)
add_executable(IlmeeeHub
    src/cpp/Hub.cpp
    src/cpp/hub/HubIcons.cpp
    res/resources.rc
    vendor/nfd/src/nfd_win.cpp
    vendor/glad4.4/src/glad.c
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(IlmeeeHub PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/include/ui
    ${CMAKE_SOURCE_DIR}/include/core_engine
    ${CMAKE_SOURCE_DIR}/vendor/nanosvg
    ${CMAKE_SOURCE_DIR}/vendor/nfd/include
    ${CMAKE_SOURCE_DIR}/vendor/glad4.4/include
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${JSON_DIR}
)
target_link_libraries(IlmeeeHub PRIVATE
    PkgConfig::SDL3
    OpenGL::GL
    ilmeee_net
    Threads::Threads
    ole32 uuid shell32
)
# A GUI app: no console window when started from the Start menu. Output still
# goes to a pipe when something captures it.
# UNICODE is defined project-wide, so SDL_main.h emits wWinMain (not WinMain);
# -municode makes the MinGW CRT call that entry point.
target_link_options(IlmeeeHub PRIVATE -mwindows -municode)

# ---- stage 3: GameEngineSDL (the editor) ------------------------------------
# Same sources as MAIN_PROJECT_SOURCE in src/cpp/CMakeLists.txt, minus
# src/cpp/optimizer (OpenCL; nothing calls it, and MSYS2 CI has no CL headers). Windows
# differences live in the sources (#ifdef _WIN32): ilmeee::Process instead of
# fork/exec, SDL message boxes instead of GTK, Win32 system info, no Discord.
# The engine process (HandlerIlmeeeEngine + libIlmeeeEngine.dll +
# libIlmeeeEditor.dll) is defined below the editor.

set(ILMEEE_EDITOR_SOURCES
    src/cpp/core_engine/WorldText.cpp
    src/cpp/core_engine/WorldTextRuntime.cpp
    src/cpp/main.cpp
    src/cpp/ui/MainWindow.cpp
    src/cpp/ui/McpTools.cpp
    src/cpp/ui/CollabPanel.cpp
    src/cpp/ui/CollabChatPanel.cpp
    src/cpp/ui/AcpPanel.cpp
    src/cpp/ui/LightingPanel.cpp
    src/cpp/ui/ColliderGizmoPrefs.cpp
    src/cpp/ui/EffectsPanel.cpp
    src/cpp/ui/McpEffects.cpp
    src/cpp/ui/CharacterPanel.cpp
    src/cpp/ApplicationManager.cpp
    src/cpp/ui/SecondaryWindow.cpp
    src/cpp/ui/VideoPlayer.cpp
    src/cpp/ui/assets.cpp
    src/cpp/ui/HandlerProject.cpp
    src/cpp/ui/ScriptDialogs.cpp
    src/cpp/ui/NativeScriptInspector.cpp
    src/cpp/ui/PrefabEditor.cpp
    src/cpp/ui/DialogInspector.cpp
    src/cpp/ui/AnimationEditor.cpp
    src/cpp/ui/CinematicEditor.cpp
    src/cpp/ui/SceneManager.cpp
    src/cpp/ui/AnimationControllerEditor.cpp
    src/cpp/ui/SpringBoneInspector.cpp
    src/cpp/ui/CharacterCreatorPanel.cpp
    src/cpp/ui/EnvironmentCreatorPanel.cpp
    src/cpp/ui/PropInspector.cpp
    src/cpp/ui/McpProps.cpp
    src/cpp/ui/HandlerChildWindow.cpp
    src/cpp/ui/GameBuildPanel.cpp
    src/cpp/ui/XrPanel.cpp
    src/cpp/xr/XrSimulator.cpp
    src/cpp/ui/ViewportGizmo.cpp
    src/cpp/core_engine/SceneSerializer.cpp
    src/cpp/core_engine/SceneRenderer.cpp
    src/cpp/core_engine/BloomPass.cpp
    src/cpp/core_engine/PostProcessPass.cpp
    src/cpp/core_engine/ParticleSystem.cpp
    src/cpp/core_engine/SkeletalAnimation.cpp
    src/cpp/core_engine/AnimationAuthoring.cpp
    src/cpp/core_engine/AnimationTooling.cpp
    src/cpp/core_engine/AnimationPreview.cpp
    src/cpp/core_engine/AnimationRuntime.cpp
    src/cpp/core_engine/CharacterAnimation.cpp
    src/cpp/core_engine/SpringBone.cpp
    src/cpp/core_engine/CharacterGenerator.cpp
    src/cpp/core_engine/EnvironmentGenerator.cpp
    src/cpp/core_engine/propgen/PropGeometry.cpp
    src/cpp/core_engine/propgen/PropMaterial.cpp
    src/cpp/core_engine/propgen/PropBake.cpp
    src/cpp/core_engine/propgen/PropLibrary.cpp
    src/cpp/core_engine/propgen/PropGenerator.cpp
    src/cpp/core_engine/propgen/PropPackage.cpp
    src/cpp/core_engine/CharacterSculpt.cpp
    src/cpp/core_engine/CharacterFaceFit.cpp
    src/cpp/core_engine/CharacterPaint.cpp
    src/cpp/core_engine/AnimationController.cpp
    src/cpp/core_engine/AudioEngine.cpp
    src/cpp/core_engine/AudioFx.cpp
    src/cpp/core_engine/VoiceCodec.cpp
    src/cpp/core_engine/VoiceChat.cpp
    src/cpp/core_engine/VideoDecoder.cpp
    src/cpp/core_engine/MediaHttp.cpp
    src/cpp/core_engine/MediaSystem.cpp
    src/cpp/core_engine/SceneLoader.cpp
    src/cpp/core_engine/Cinematic.cpp
    src/cpp/core_engine/SceneFlow.cpp
    src/cpp/core_engine/SceneRuntime.cpp
    src/cpp/core_engine/GameUI.cpp
    src/cpp/core_engine/DialogSystem.cpp
    src/cpp/core_engine/MovementScript.cpp
    src/cpp/core_engine/MovementRuntime.cpp
    src/cpp/core_engine/PhysicsWorld.cpp
    src/cpp/core_engine/PhysicsRuntime.cpp
    src/cpp/core_engine/UserMovementScripts.cpp
    src/cpp/core_engine/ScriptApiDocs.cpp
    src/cpp/core_engine/ScriptWorkspace.cpp
    src/cpp/core_engine/NativeScripts.cpp
    src/cpp/core_engine/NativeScriptScene.cpp
    src/cpp/core_engine/ParamFader.cpp
    src/cpp/core_engine/GameBuilder.cpp
    src/cpp/core_engine/ModelDependencies.cpp
    src/cpp/core_engine/EditorSessionHistory.cpp
    src/cpp/core_engine/Builder.cpp
    src/cpp/core_engine/TextureManager.cpp
    src/cpp/core_engine/Check_Environment.cpp
    src/cpp/core_engine/Discordrich.cpp
    src/cpp/core_engine/PMXLoader.cpp
    src/cpp/core_engine/CharacterReference.cpp src/cpp/core_engine/CharacterFaceShape.cpp
    src/cpp/core_engine/ModelThumbnail.cpp
    src/cpp/core_engine/SoftwareRaster.cpp
    src/cpp/core_engine/GifWriter.cpp
    src/cpp/ui/SvgIconManager.cpp
    src/cpp/core_engine/core_editor/EditorDockSpace.cpp
    src/cpp/core_engine/core_editor/EditorTheme.cpp
    src/cpp/core_engine/core_editor/panels/PanelManager.cpp
    src/cpp/core_engine/core_editor/panels/VideoPlayerPanel.cpp
    src/cpp/vulkan/texture.cpp
    src/cpp/vulkan/VkBuffer.cpp
    src/cpp/vulkan/VkDevice.cpp
    src/cpp/vulkan/VkTools.cpp
    src/cpp/vulkan/VulkanBase.cpp
    src/cpp/vulkan/VulkanDiagnostics.cpp
    src/cpp/vulkan/vulkanhandler.cpp
    vendor/nfd/src/nfd_win.cpp
    vendor/glad4.4/src/glad.c
    res/resources.rc
)
add_executable(GameEngineSDL ${ILMEEE_EDITOR_SOURCES} ${IMGUI_SOURCES})
target_include_directories(GameEngineSDL PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/include/vulkan
    ${CMAKE_SOURCE_DIR}/vendor/nanosvg
    ${CMAKE_SOURCE_DIR}/vendor/nfd/include
    ${CMAKE_SOURCE_DIR}/vendor/glad4.4/include
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${JSON_DIR}
    ${STB_INCLUDE_DIRS}
)
string(STRIP "${CMAKE_CXX_COMPILER_ARG1}" ILMEEE_CXX_ARG_TRIMMED)
target_compile_definitions(GameEngineSDL PRIVATE
    ILMEEE_HAS_FFMPEG
    ILMEEE_SCRIPT_INCLUDE="${CMAKE_SOURCE_DIR}/include"
    ILMEEE_SCRIPT_COMPILER="${CMAKE_CXX_COMPILER}"
    ILMEEE_SCRIPT_COMPILER_ARG="${ILMEEE_CXX_ARG_TRIMMED}")
target_link_libraries(GameEngineSDL PRIVATE
    ilmeee_net
    PkgConfig::SDL3
    Vulkan::Vulkan
    KTX::ktx
    OpenGL::GL
    glm::glm
    ufbx
    ilmeee_gltf
    stb_impl
    PkgConfig::FFMPEG
    PkgConfig::CURL
    Threads::Threads
    ole32 uuid shell32 advapi32
)

if(OPUS_FOUND)
    target_compile_definitions(GameEngineSDL PRIVATE ILMEEE_HAS_OPUS)
    target_link_libraries(GameEngineSDL PRIVATE PkgConfig::OPUS)
endif()

# ---- stage 3: engine process -------------------------------------------------
# GameEngineSDL starts HandlerIlmeeeEngine.exe, which loads the two DLLs
# (ilmeee::OpenLibrary) and talks back over the IPC WebSocket. On Linux the
# loading window is GTK; on Windows progress goes to the log instead.
# Unlike a Linux .so a DLL must resolve every symbol at link time, so the
# DLLs list only the sources their exports really need.

add_library(IlmeeeEngine SHARED
    src/cpp/core_engine/core/CoreDebugger.cpp
    src/cpp/core_engine/core/GameEngine.cpp
    src/cpp/core_engine/core/LifeCycleManager.cpp
    res/IlmeeeEngine.rc
)
target_include_directories(IlmeeeEngine PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(IlmeeeEngine PRIVATE GAMEENGINE_EXPORTS)
target_link_libraries(IlmeeeEngine PRIVATE Threads::Threads)

add_library(IlmeeeEditor SHARED
    src/cpp/core_engine/core_editor/IlmeeeEditor.cpp
    vendor/nfd/src/nfd_win.cpp
    vendor/glad4.4/src/glad.c
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    res/IlmeeeEditor.rc
)
target_include_directories(IlmeeeEditor PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/vendor/nfd/include
    ${CMAKE_SOURCE_DIR}/vendor/glad4.4/include
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${JSON_DIR}
)
target_compile_definitions(IlmeeeEditor PRIVATE ILMEEEDITOR_EXPORTS)
target_link_libraries(IlmeeeEditor PRIVATE
    ilmeee_net PkgConfig::SDL3 OpenGL::GL Threads::Threads ole32 uuid shell32)

add_executable(HandlerIlmeeeEngine src/cpp/core_engine/core/Launcher.cpp res/resources.rc)
target_include_directories(HandlerIlmeeeEngine PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${JSON_DIR})
target_link_libraries(HandlerIlmeeeEngine PRIVATE Threads::Threads)
# Loaded at run time, but must be built (and installed) with the handler.
add_dependencies(HandlerIlmeeeEngine IlmeeeEngine IlmeeeEditor)

# ---- install layout (consumed by installer/windows/package.sh) --------------

set(ILMEEE_WINDOWS_RELEASE_TARGETS IlmeeePlayer IlmeeeHub GameEngineSDL
    HandlerIlmeeeEngine IlmeeeEngine IlmeeeEditor)
install(TARGETS ${ILMEEE_WINDOWS_RELEASE_TARGETS}
    RUNTIME DESTINATION ${ILMEEE_WIN_BIN_DIR}
    LIBRARY DESTINATION ${ILMEEE_WIN_BIN_DIR}
    ARCHIVE DESTINATION lib EXCLUDE_FROM_ALL) # import libs: not shipped
# Authoring sources (.blend, archives) are not runtime data: keep them out of
# the installer (~100 MB).
install(DIRECTORY ${CMAKE_SOURCE_DIR}/assets/ DESTINATION ${ILMEEE_WIN_ASSET_DIR}
    PATTERN "*.blend" EXCLUDE
    PATTERN "*.blend1" EXCLUDE
    PATTERN "*.zip" EXCLUDE)
# Public headers: the SDK for project scripts (NativeScripts looks for
# <exe dir>/include/core_engine/core/Component.hpp).
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/ DESTINATION include
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")
install(FILES ${CMAKE_SOURCE_DIR}/LICENSE ${CMAKE_SOURCE_DIR}/README.md
    DESTINATION ${ILMEEE_WIN_BIN_DIR} OPTIONAL)

# Lets CI and the packager know what this build produced.
file(WRITE ${CMAKE_BINARY_DIR}/windows-targets.txt
    "release=${ILMEEE_WINDOWS_RELEASE_TARGETS}\ntests=${ILMEEE_WINDOWS_TESTS}\n")

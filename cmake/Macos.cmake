# macOS build (Apple Clang + libc++), included from the root CMakeLists.txt
# instead of the Linux/NixOS target graph, which hard-requires GTK, libnotify,
# X11 and /proc. Same staged approach as cmake/Windows.cmake.
#
# Plan: .roadmap/claude/21-Roadmap_Port_MacOS-02122026.md
#
#   stage 1  core libraries + portable tests
#   stage 2  IlmeeePlayer (game runtime)
#   stage 3  editor: GameEngineSDL + HandlerIlmeeeEngine + engine dylibs
#   stage 4  IlmeeeHub + IlmeeeEngine.app (installer/macos/package.sh)
#
# `cmake --install build --prefix dist/IlmeeeEngine.app` lays out the bundle:
#   Contents/MacOS/      executables (IlmeeeHub is CFBundleExecutable)
#   Contents/Frameworks/ our dylibs (+ third-party ones, added by package.sh)
#   Contents/Resources/  assets/, include/ (script SDK)
# Executables find Frameworks through @executable_path/../Frameworks and the
# engine data through ilmeee::EnterEngineDataDir() (-> Contents/Resources).
#
# Target machine: macOS 13 Ventura, Intel. Configure with
#   -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 -DCMAKE_OSX_ARCHITECTURES=x86_64
# (the CI does); every dependency must be built for the same minimum OS.

message(STATUS "Ilmeee: macOS build - core, tests, IlmeeePlayer, GameEngineSDL, IlmeeeHub")

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "macOS: build with Apple Clang (Xcode / Command Line Tools) or another Clang.")
endif()
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    message(WARNING "CMAKE_OSX_DEPLOYMENT_TARGET is not set: binaries will need this Mac's macOS version or newer.")
endif()

# Apple Clang 15 (Xcode 15, the newest on Ventura) has no -std=c++2c, and the
# engine only uses C++20/23 features, so C++23 here instead of the root's 26.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

enable_language(OBJC) # vendor/nfd/src/nfd_cocoa.m

set(ILMEEE_MAC_BIN_DIR Contents/MacOS)
set(ILMEEE_MAC_LIB_DIR Contents/Frameworks)
set(ILMEEE_MAC_RES_DIR Contents/Resources)

# Relocatable bundle: never bake build-machine paths into installed binaries.
set(CMAKE_MACOSX_RPATH ON)
set(CMAKE_INSTALL_RPATH "@executable_path/../Frameworks;@loader_path")
set(CMAKE_INSTALL_NAME_DIR "@rpath")
# OpenGL is deprecated (not removed) on macOS; the Hub still uses GL 3.3 core.
add_compile_definitions(GL_SILENCE_DEPRECATION)

find_package(PkgConfig REQUIRED)
find_package(SDL3 REQUIRED CONFIG)
find_package(Vulkan REQUIRED)
find_package(glm REQUIRED)
find_package(Ktx REQUIRED)
find_package(Threads REQUIRED)
find_package(CURL REQUIRED) # the SDK's libcurl (/usr/lib/libcurl.4.dylib)
find_package(OpenGL REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
    libavformat libavcodec libavutil libswresample libswscale)
# Voice chat codec; optional (falls back to ADPCM, see VoiceCodec.hpp).
pkg_check_modules(OPUS IMPORTED_TARGET opus)
find_path(STB_INCLUDE_DIRS NAMES stb/stb_image.h REQUIRED)

set(ILMEEE_MAC_FRAMEWORKS
    "-framework Cocoa"
    "-framework UniformTypeIdentifiers") # nfd_cocoa.m (UTType, macOS 11+)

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

# IXWebSocket with Apple's SecureTransport for wss:// (realtime collab): no
# OpenSSL to bundle, and certificates come from the system keychain.
option(ILMEEE_NET_TLS "Build IXWebSocket with TLS (wss:// for realtime collab)" ON)
set(ILMEEE_HAVE_TLS ${ILMEEE_NET_TLS})
set(USE_TLS ${ILMEEE_HAVE_TLS} CACHE BOOL "" FORCE)
set(USE_OPEN_SSL OFF CACHE BOOL "" FORCE)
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
target_link_libraries(ilmeee_net PRIVATE ixwebsocket acp::acp PUBLIC Threads::Threads)
if(ILMEEE_HAVE_TLS)
    target_compile_definitions(ilmeee_net PRIVATE ILMEEE_NET_HAVE_TLS=1)
endif()

# ---- stage 1: portable tests (run in CI) ------------------------------------

set(ILMEEE_MACOS_TESTS
    TestNetProtocol TestWsTransport TestCollabClient TestProjectSync TestLanDiscovery TestMcpServer TestAcpClient
    TestVoiceChat
    TestSceneFormat TestGltf TestTransformMath TestPhysics TestCinematic TestMovementScripts TestProcess
    TestNativeScripts)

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
# Compiles + loads real script modules with the native clang++ (Mach-O flags,
# compiler discovery order): the part of the port most likely to break.
add_executable(TestNativeScripts test/TestNativeScripts.cpp
    src/cpp/core_engine/NativeScripts.cpp src/cpp/core_engine/ScriptWorkspace.cpp)
target_include_directories(TestNativeScripts PRIVATE ${JSON_DIR})
target_link_libraries(TestNativeScripts PRIVATE Threads::Threads glm::glm)
target_compile_definitions(TestNativeScripts PRIVATE
    ILMEEE_SCRIPT_INCLUDE="${CMAKE_SOURCE_DIR}/include")
foreach(_t IN LISTS ILMEEE_MACOS_TESTS)
    target_include_directories(${_t} PRIVATE ${CMAKE_SOURCE_DIR}/include)
    # Tests run in the Release CI build, but several call the code under test
    # inside assert() (e.g. assert(server.Start(...))): keep assert alive.
    target_compile_options(${_t} PRIVATE -UNDEBUG)
endforeach()

# ---- stage 2: IlmeeePlayer (game runtime) -----------------------------------
# Same sources as the Linux/Windows targets.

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
    SDL3::SDL3
    Vulkan::Vulkan
    KTX::ktx
    glm::glm
    ufbx
    ilmeee_gltf
    stb_impl
    PkgConfig::FFMPEG
    CURL::libcurl
    Threads::Threads
)

# ---- stage 4: IlmeeeHub (project launcher + online workspaces) --------------
# SDL3 + OpenGL 3.3 core (forward-compatible on macOS) + ImGui, NFD's Cocoa
# backend for the folder picker. Launches GameEngineSDL next to it.

add_executable(IlmeeeHub
    src/cpp/Hub.cpp
    src/cpp/hub/HubIcons.cpp
    vendor/nfd/src/nfd_cocoa.m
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
    SDL3::SDL3
    OpenGL::GL
    ilmeee_net
    Threads::Threads
    ${ILMEEE_MAC_FRAMEWORKS}
)

# ---- stage 3: GameEngineSDL (the editor) ------------------------------------
# Same sources as the Windows target, minus src/cpp/optimizer (OpenCL is
# deprecated on macOS and nothing calls it). No Discord SDK (stubbed through
# __has_include).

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
    vendor/nfd/src/nfd_cocoa.m
    vendor/glad4.4/src/glad.c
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
# No ILMEEE_SCRIPT_COMPILER here: the build machine's clang++ path means
# nothing on a user's Mac. Script compiles discover Apple clang / Zig at run
# time (NativeScripts.cpp, DiscoverCompilerCandidates).
target_compile_definitions(GameEngineSDL PRIVATE
    ILMEEE_HAS_FFMPEG
    ILMEEE_SCRIPT_INCLUDE="${CMAKE_SOURCE_DIR}/include")
target_link_libraries(GameEngineSDL PRIVATE
    ilmeee_net
    SDL3::SDL3
    Vulkan::Vulkan
    KTX::ktx
    OpenGL::GL
    glm::glm
    ufbx
    ilmeee_gltf
    stb_impl
    PkgConfig::FFMPEG
    CURL::libcurl
    Threads::Threads
    ${ILMEEE_MAC_FRAMEWORKS}
)

if(OPUS_FOUND)
    target_compile_definitions(GameEngineSDL PRIVATE ILMEEE_HAS_OPUS)
    target_link_libraries(GameEngineSDL PRIVATE PkgConfig::OPUS)
endif()

# ---- stage 3: engine process -------------------------------------------------
# GameEngineSDL starts HandlerIlmeeeEngine, which loads the two dylibs
# (ilmeee::OpenLibrary) and talks back over the IPC WebSocket. Like a DLL, a
# dylib must resolve every symbol at link time, so the same trimmed source
# lists as on Windows.

add_library(IlmeeeEngine SHARED
    src/cpp/core_engine/core/CoreDebugger.cpp
    src/cpp/core_engine/core/GameEngine.cpp
    src/cpp/core_engine/core/LifeCycleManager.cpp
)
target_include_directories(IlmeeeEngine PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(IlmeeeEngine PRIVATE GAMEENGINE_EXPORTS)
target_link_libraries(IlmeeeEngine PRIVATE Threads::Threads)

add_library(IlmeeeEditor SHARED
    src/cpp/core_engine/core_editor/IlmeeeEditor.cpp
    vendor/nfd/src/nfd_cocoa.m
    vendor/glad4.4/src/glad.c
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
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
    ilmeee_net SDL3::SDL3 OpenGL::GL Threads::Threads ${ILMEEE_MAC_FRAMEWORKS})

add_executable(HandlerIlmeeeEngine src/cpp/core_engine/core/Launcher.cpp)
target_include_directories(HandlerIlmeeeEngine PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${JSON_DIR})
target_link_libraries(HandlerIlmeeeEngine PRIVATE Threads::Threads)
# Loaded at run time, but must be built (and installed) with the handler.
add_dependencies(HandlerIlmeeeEngine IlmeeeEngine IlmeeeEditor)

# ---- install layout = the .app bundle (installer/macos/package.sh) -----------

set(ILMEEE_MACOS_RELEASE_TARGETS IlmeeePlayer IlmeeeHub GameEngineSDL
    HandlerIlmeeeEngine IlmeeeEngine IlmeeeEditor)
install(TARGETS ${ILMEEE_MACOS_RELEASE_TARGETS}
    RUNTIME DESTINATION ${ILMEEE_MAC_BIN_DIR}
    LIBRARY DESTINATION ${ILMEEE_MAC_LIB_DIR})
# Authoring sources (.blend, archives) are not runtime data.
install(DIRECTORY ${CMAKE_SOURCE_DIR}/assets/ DESTINATION ${ILMEEE_MAC_RES_DIR}/assets
    PATTERN "*.blend" EXCLUDE
    PATTERN "*.blend1" EXCLUDE
    PATTERN "*.zip" EXCLUDE)
# Public headers: the SDK for project scripts (NativeScripts looks for
# Contents/Resources/include/core_engine/core/Component.hpp).
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/ DESTINATION ${ILMEEE_MAC_RES_DIR}/include
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")
install(FILES ${CMAKE_SOURCE_DIR}/LICENSE ${CMAKE_SOURCE_DIR}/README.md
    DESTINATION ${ILMEEE_MAC_RES_DIR} OPTIONAL)

# Lets CI and the packager know what this build produced.
file(WRITE ${CMAKE_BINARY_DIR}/macos-targets.txt
    "release=${ILMEEE_MACOS_RELEASE_TARGETS}\ntests=${ILMEEE_MACOS_TESTS}\n")

cmake_minimum_required(VERSION 4.1)
project(GameEngineSDL VERSION 1.0.0)

# Set C++ standard
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# No C++20 modules here. With C++20+ and Clang (Zig) + Ninja, CMake would
# otherwise run clang-scan-deps on every source, which Zig does not ship
# ("CMAKE_CXX_COMPILER_CLANG_SCAN_DEPS-NOTFOUND" on the Windows CI).
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
add_compile_definitions(__cpp_lib_constexpr_exceptions=0)
# set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=address -g")
option(BUILD_SHARED_LIBS "Build GameEngine as a shared libraries" ON)

# ---------------------------------------------------------------------------
# Layout and linker policy (shared by every target in this project)
#
#   build/bin        -> executables
#   build/lib        -> shared libraries
#   <prefix>/{bin,lib,assets,share}  -> staged tree (see `make bundle`)
#
# Binaries locate their sibling libraries through a relative RPATH ($ORIGIN),
# never an absolute path, so the staged tree can be extracted anywhere on any
# distro without LD_LIBRARY_PATH or a launcher wrapper.
# ---------------------------------------------------------------------------
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif()

# No prefix is forced here: `make` builds into build/, and `make bundle` stages
# a self-contained tree that an installer script can drop anywhere (typically
# /opt/ilmeeeengine). Override with -DCMAKE_INSTALL_PREFIX=... when you really
# want a system install.

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# Keep the build tree runnable straight out of build/bin ...
set(CMAKE_SKIP_BUILD_RPATH OFF)
set(CMAKE_BUILD_WITH_INSTALL_RPATH OFF)
set(CMAKE_BUILD_RPATH "${CMAKE_BINARY_DIR}/lib")
# ... and make the installed tree relocatable.
set(CMAKE_INSTALL_RPATH "$ORIGIN:$ORIGIN/../lib")
# Deliberately OFF: appending the linker's search paths would bake absolute
# host paths (nix store, /usr/lib) into the installed binaries and defeat the
# whole point. The bundle ships those dependencies in lib/ instead.
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH OFF)

# The C++ runtime is folded into every binary rather than shipped as a .so:
# libstdc++/libgcc are the one pair of dependencies that must never be older
# than the code linking them, and a bundled copy would also shadow the host's
# for anything the process dlopen()s (Mesa, the Vulkan ICD). Static here means
# the runtime always matches the compiler that produced the binary, while
# libc itself still comes from the host, as it must.
if(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_link_options($<$<NOT:$<CONFIG:Debug>>:-static-libstdc++>
                     $<$<NOT:$<CONFIG:Debug>>:-static-libgcc>)
endif()

# Directory names inside the install prefix, reused by the install() rules below.
set(ILMEEE_BIN_DIR    bin)
set(ILMEEE_LIB_DIR    lib)
set(ILMEEE_ASSET_DIR  assets)
set(ILMEEE_SHARE_DIR  share/ilmeeeengine)
# Set output directories specifically for library targets

# Crash reports name the exact build (all platforms; commit of the last configure).
execute_process(COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE ILMEEE_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT ILMEEE_GIT_COMMIT)
    set(ILMEEE_GIT_COMMIT unknown)
endif()
set_source_files_properties(src/cpp/core_engine/CrashReporter.cpp PROPERTIES COMPILE_DEFINITIONS
    "ILMEEE_VERSION=\"${PROJECT_VERSION}\";ILMEEE_GIT_COMMIT=\"${ILMEEE_GIT_COMMIT}\"")

# Windows (MSYS2/MinGW) has its own, staged target graph: everything below
# hard-requires GTK, libnotify, X11 and POSIX process APIs. See
# cmake/Windows.cmake and .roadmap/claude/18-Roadmap_Port_Windows-23112026.md.
if(WIN32)
    include(${CMAKE_SOURCE_DIR}/cmake/Windows.cmake)
    return()
endif()
# macOS: same idea (Apple Clang, .app bundle). See cmake/Macos.cmake and
# .roadmap/claude/21-Roadmap_Port_MacOS-02122026.md.
if(APPLE)
    include(${CMAKE_SOURCE_DIR}/cmake/Macos.cmake)
    return()
endif()

add_subdirectory(test)
add_subdirectory(src)
add_subdirectory(include)
add_subdirectory(vendor)
message(STATUS "SOURCES_CPP: ${SOURCES}")
message(STATUS "SOURCE_CORE_ENGINE: ${SOURCES_CORE_ENGINE}")
message(STATUS "SOURCE_UI: ${SOURCES_UI}")
message(STATUS "SOURCE_VULKAN: ${SOURCES_VULKAN}")
# Compiler-specific options
# if(MSVC)
#     add_compile_options(/W4)
#     add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
# else()
#     add_compile_options(-Wall -Wextra -pedantic)
# endif()

set(SOURCE_TEST
    src/cpp/ui/assets.cpp
    include/ui/assets.hpp
    src/cpp/ui/test_main.cpp
)

set(SOURCE_TEST_GLSL
    src/cpp/test_glsl.cpp
)

# Add ImGui source files
set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/vendor/imgui)
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp
)

set(SOURCE_HANDLER
    src/cpp/core_engine/core/Launcher.cpp
    src/cpp/core_engine/core/HandlerLauncher.cpp
)

set(IMGUI_TEST
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdlrenderer2.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
    ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp
)

set(JSON_DIR ${CMAKE_SOURCE_DIR}/vendor/nlohmann)
set(JSON
    ${JSON_DIR}/json.hpp
)

set(GLAD_4_DIR ${CMAKE_SOURCE_DIR}/vendor/glad4.4)
set(GLAD_4
    ${GLAD_4_DIR}/src/glad.c
)

file(COPY assets DESTINATION ${CMAKE_BINARY_DIR})

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
find_package(glfw3 REQUIRED)
find_package(Vulkan REQUIRED)
find_package(GLEW REQUIRED)
find_package(OpenGL REQUIRED)
find_package(Ktx REQUIRED)
find_package(OpenCL REQUIRED)
pkg_check_modules(GTK3 REQUIRED gtk+-3.0)
pkg_check_modules(LIBNOTIFY REQUIRED libnotify)
pkg_check_modules(XCB REQUIRED xcb)
pkg_check_modules(X11 REQUIRED x11)

# FFMPEG is usually handled via pkg-config or custom find module
pkg_check_modules(FFMPEG REQUIRED libavformat libavcodec libavutil libswresample libswscale)

# Voice chat codec (realtime collab). Optional: without it voice uses IMA
# ADPCM, which every build speaks, so builds with and without Opus interop.
pkg_check_modules(OPUS IMPORTED_TARGET opus)

# Find stb headers
find_path(STB_INCLUDE_DIRS NAMES stb/stb_image.h REQUIRED)


link_directories(
    ${GTK3_LIBRARY_DIRS}
    ${LIBNOTIFY_LIBRARY_DIRS}
    ${XCB_LIBRARY_DIRS}
    ${X11_LIBRARY_DIRS}
    ${FFMPEG_LIBRARY_DIRS}
)
find_package(glm REQUIRED)

# ufbx — vendored single-file FBX importer (MIT). Built as a small static
# lib so ufbx.c compiles once; PUBLIC include dir propagates to consumers.
add_library(ufbx STATIC ${CMAKE_SOURCE_DIR}/vendor/ufbx/ufbx.c)
target_include_directories(ufbx PUBLIC ${CMAKE_SOURCE_DIR}/vendor/ufbx)
target_link_libraries(ufbx PUBLIC m)

# glTF 2.0 importer: vendored cgltf (MIT, vendor/cgltf) + the engine's loader
# (static meshes, materials, embedded textures). Linked wherever ufbx is.
add_library(ilmeee_gltf STATIC ${CMAKE_SOURCE_DIR}/src/cpp/core_engine/GltfModel.cpp)
target_include_directories(ilmeee_gltf PUBLIC ${CMAKE_SOURCE_DIR}/vendor/cgltf
    ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(ilmeee_gltf PUBLIC glm::glm)

# stb_image — header-only; compiled once here so every target links the same
# single definition instead of each TU trying to emit its own.
add_library(stb_impl STATIC ${CMAKE_SOURCE_DIR}/vendor/stb_impl.c
    ${CMAKE_SOURCE_DIR}/vendor/stb_vorbis_impl.c)
target_include_directories(stb_impl PUBLIC ${STB_INCLUDE_DIRS})
target_link_libraries(stb_impl PUBLIC m)

# ilmeee_net — engine IPC message layer (envelope, MessageBus, transports).
# Depends only on the vendored nlohmann/json so it can be linked into the
# editor, the handler and the hub alike, and tested without a GPU.
#
# IXWebSocket (vendored, see vendor/ixwebsocket/VENDORED.txt) is built static
# so it disappears into ilmeee_net instead of becoming one more .so to bundle.
# BUILD_SHARED_LIBS is shadowed only for this subdirectory. No zlib:
# per-message deflate is disabled anyway.
#
# TLS (OpenSSL) is on for desktop builds: the IPC bus stays plain ws:// on
# loopback, but the realtime collaboration client (CollabClient) dials the
# public server over wss:// through the tunnel. ILMEEE_NET_TLS=OFF builds
# without it (wss:// URLs then fail to connect with a clear error).
option(ILMEEE_NET_TLS "Build IXWebSocket with OpenSSL (wss:// for realtime collab)" ON)
set(ILMEEE_HAVE_TLS OFF)
if(ILMEEE_NET_TLS)
    find_package(OpenSSL QUIET)
    if(OPENSSL_FOUND)
        set(ILMEEE_HAVE_TLS ON)
    else()
        message(WARNING "OpenSSL not found: realtime collab will only support ws:// (add openssl to shell.nix)")
    endif()
endif()
set(USE_TLS ${ILMEEE_HAVE_TLS} CACHE BOOL "" FORCE)
set(USE_OPEN_SSL ${ILMEEE_HAVE_TLS} CACHE BOOL "" FORCE)
set(USE_ZLIB OFF CACHE BOOL "" FORCE)
set(IXWEBSOCKET_INSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(vendor/ixwebsocket EXCLUDE_FROM_ALL)
unset(BUILD_SHARED_LIBS)
# Unmodified upstream code; its warnings (mostly zlib-off stubs) are not ours.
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
target_link_libraries(ilmeee_net PRIVATE ixwebsocket acp::acp)
# Hashes whole projects (GBs) for online workspaces: keep it fast in Debug too.
set_source_files_properties(src/cpp/core_engine/net/ProjectSync.cpp PROPERTIES COMPILE_OPTIONS "-O2")
# Software rasterizer + GIF quantizer run per-frame/per-tile loops even in Debug builds.
set_source_files_properties(
    src/cpp/core_engine/AnimationPreview.cpp
    src/cpp/core_engine/GifWriter.cpp
    src/cpp/core_engine/SoftwareRaster.cpp
    src/cpp/core_engine/SkeletalAnimation.cpp
    src/cpp/core_engine/SpringBone.cpp
    PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>")
if(ILMEEE_HAVE_TLS)
    target_compile_definitions(ilmeee_net PRIVATE ILMEEE_NET_HAVE_TLS=1)
endif()

add_executable(TestNetProtocol test/net/TestNetProtocol.cpp)
target_link_libraries(TestNetProtocol PRIVATE ilmeee_net)

add_executable(TestWsTransport test/net/TestWsTransport.cpp)
target_link_libraries(TestWsTransport PRIVATE ilmeee_net)

# Realtime collab client. The offline part (conflict rules, entity codec)
# always runs; the online part needs a server: set ILMEEE_RT_URL (and
# ILMEEE_RT_TOKEN), e.g. `make -C server/realtime run` in another shell.
add_executable(TestCollabClient test/net/TestCollabClient.cpp)
target_link_libraries(TestCollabClient PRIVATE ilmeee_net glm::glm)
# Voice chat codecs, jitter buffer, voice gate (no audio device needed).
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

# Portable child process (Hub -> editor launch); spawns itself as the child.
add_executable(TestProcess test/TestProcess.cpp)
target_link_libraries(TestProcess PRIVATE ilmeee_net)
# Crashes a child on purpose and checks the report and the issue URL.
add_executable(TestCrashReporter test/TestCrashReporter.cpp)
target_link_libraries(TestCrashReporter PRIVATE ilmeee_net)

add_executable(TestMcpServer test/net/TestMcpServer.cpp)
target_link_libraries(TestMcpServer PRIVATE ilmeee_net ixwebsocket)

add_executable(TestAcpClient test/net/TestAcpClient.cpp)
target_link_libraries(TestAcpClient PRIVATE ilmeee_net acp::acp)

add_executable(TestTransformMath test/TestTransformMath.cpp)
target_link_libraries(TestTransformMath PRIVATE glm::glm)

add_executable(TestFrustum test/TestFrustum.cpp)
target_include_directories(TestFrustum PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(TestFrustum PRIVATE glm::glm)

add_executable(TestPMXLoader test/TestPMXLoader.cpp
    src/cpp/core_engine/PMXLoader.cpp)
target_include_directories(TestPMXLoader PRIVATE ${CMAKE_SOURCE_DIR}/include
    ${GTK3_INCLUDE_DIRS} ${LIBNOTIFY_INCLUDE_DIRS})
target_link_libraries(TestPMXLoader PRIVATE glm::glm)

add_executable(TestDeviceMonitor test/TestDeviceMonitor.cpp)

add_executable(TestSkeletalAnimation test/TestSkeletalAnimation.cpp
    src/cpp/core_engine/SkeletalAnimation.cpp src/cpp/core_engine/AnimationController.cpp
    src/cpp/core_engine/SpringBone.cpp)
target_include_directories(TestSkeletalAnimation PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(TestSkeletalAnimation PRIVATE glm::glm PkgConfig::SDL3)
target_compile_definitions(TestSkeletalAnimation PRIVATE ILMEEE_TEST_MOTION_DIR="${CMAKE_SOURCE_DIR}/assets/motions")

# Blend shapes, expression presets and clip crossfades.
add_executable(TestCharacterAnimation test/TestCharacterAnimation.cpp
    src/cpp/core_engine/CharacterAnimation.cpp src/cpp/core_engine/SkeletalAnimation.cpp
    src/cpp/core_engine/PMXLoader.cpp)
target_include_directories(TestCharacterAnimation PRIVATE ${CMAKE_SOURCE_DIR}/include
    ${GTK3_INCLUDE_DIRS} ${LIBNOTIFY_INCLUDE_DIRS})
target_link_libraries(TestCharacterAnimation PRIVATE glm::glm PkgConfig::SDL3
    ${GTK3_LIBRARIES} ${LIBNOTIFY_LIBRARIES})

add_executable(TestAnimationTooling test/TestAnimationTooling.cpp
    src/cpp/core_engine/AnimationAuthoring.cpp src/cpp/core_engine/AnimationTooling.cpp
    src/cpp/core_engine/AnimationPreview.cpp src/cpp/core_engine/GifWriter.cpp
    src/cpp/core_engine/SoftwareRaster.cpp src/cpp/core_engine/PMXLoader.cpp
    src/cpp/core_engine/SkeletalAnimation.cpp src/cpp/core_engine/SpringBone.cpp)
target_include_directories(TestAnimationTooling PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${GTK3_INCLUDE_DIRS} ${LIBNOTIFY_INCLUDE_DIRS} ${STB_INCLUDE_DIRS})
target_link_libraries(TestAnimationTooling PRIVATE
    glm::glm PkgConfig::SDL3 ilmeee_net ixwebsocket stb_impl
    ${GTK3_LIBRARIES} ${LIBNOTIFY_LIBRARIES})
target_compile_definitions(TestAnimationTooling PRIVATE ILMEEE_TEST_MOTION_DIR="${CMAKE_SOURCE_DIR}/assets/motions")

add_executable(TestSceneFormat test/TestSceneFormat.cpp)
target_link_libraries(TestSceneFormat PRIVATE glm::glm)
add_executable(TestGltf test/TestGltf.cpp)
target_link_libraries(TestGltf PRIVATE ilmeee_gltf)

add_executable(TestGltfSkinning test/TestGltfSkinning.cpp
    src/cpp/core_engine/AnimationAuthoring.cpp src/cpp/core_engine/SkeletalAnimation.cpp
    src/cpp/core_engine/SpringBone.cpp)
target_include_directories(TestGltfSkinning PRIVATE ${JSON_DIR})
target_link_libraries(TestGltfSkinning PRIVATE ilmeee_gltf PkgConfig::SDL3)

# Environment and prop generator, see include/core_engine/PropGenerator.hpp.
set(ILMEEE_ENVGEN_SOURCES src/cpp/core_engine/EnvironmentGenerator.cpp
    src/cpp/core_engine/propgen/PropGeometry.cpp
    src/cpp/core_engine/propgen/PropMaterial.cpp
    src/cpp/core_engine/propgen/PropBake.cpp
    src/cpp/core_engine/propgen/PropLibrary.cpp
    src/cpp/core_engine/propgen/PropGenerator.cpp
    src/cpp/core_engine/propgen/PropPackage.cpp)

# Texture painting and PNG encoding stay fast in Debug builds.
set_source_files_properties(src/cpp/core_engine/CharacterGenerator.cpp
    src/cpp/core_engine/CharacterSculpt.cpp
    src/cpp/core_engine/CharacterFaceFit.cpp
    src/cpp/core_engine/CharacterPaint.cpp
    ${ILMEEE_ENVGEN_SOURCES} PROPERTIES
    COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>")
add_executable(TestEnvironmentGenerator test/TestEnvironmentGenerator.cpp
    ${ILMEEE_ENVGEN_SOURCES})
target_include_directories(TestEnvironmentGenerator PRIVATE ${JSON_DIR} ${STB_INCLUDE_DIRS})
target_link_libraries(TestEnvironmentGenerator PRIVATE ilmeee_gltf stb_impl)
add_executable(TestCharacterGenerator test/TestCharacterGenerator.cpp
    src/cpp/core_engine/CharacterGenerator.cpp src/cpp/core_engine/CharacterSculpt.cpp
    src/cpp/core_engine/CharacterFaceFit.cpp
    src/cpp/core_engine/CharacterPaint.cpp src/cpp/core_engine/CharacterFaceShape.cpp
    src/cpp/core_engine/AnimationAuthoring.cpp src/cpp/core_engine/SkeletalAnimation.cpp
    src/cpp/core_engine/SpringBone.cpp)
target_include_directories(TestCharacterGenerator PRIVATE ${JSON_DIR} ${STB_INCLUDE_DIRS})
target_link_libraries(TestCharacterGenerator PRIVATE ilmeee_gltf stb_impl PkgConfig::SDL3)
target_compile_definitions(TestCharacterGenerator PRIVATE
    ILMEEE_TEST_TEMPLATES="${CMAKE_SOURCE_DIR}/assets/character_templates")

# Character references: software-rendered, so optimized in Debug builds too.
set_source_files_properties(src/cpp/core_engine/CharacterReference.cpp src/cpp/core_engine/CharacterFaceShape.cpp
    src/cpp/core_engine/SoftwareRaster.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>")
add_executable(TestCharacterReference test/TestCharacterReference.cpp
    src/cpp/core_engine/CharacterReference.cpp src/cpp/core_engine/CharacterFaceShape.cpp src/cpp/core_engine/CharacterGenerator.cpp
    src/cpp/core_engine/CharacterSculpt.cpp
    src/cpp/core_engine/CharacterFaceFit.cpp
    src/cpp/core_engine/CharacterPaint.cpp
    src/cpp/core_engine/ModelThumbnail.cpp src/cpp/core_engine/SoftwareRaster.cpp
    src/cpp/core_engine/PMXLoader.cpp)
target_include_directories(TestCharacterReference PRIVATE ${JSON_DIR} ${STB_INCLUDE_DIRS})
target_link_libraries(TestCharacterReference PRIVATE ilmeee_gltf ufbx stb_impl PkgConfig::SDL3)
target_compile_definitions(TestCharacterReference PRIVATE
    ILMEEE_TEST_TEMPLATES="${CMAKE_SOURCE_DIR}/assets/character_templates")

add_executable(TestCharacterSculpt test/TestCharacterSculpt.cpp
    src/cpp/core_engine/CharacterReference.cpp src/cpp/core_engine/CharacterFaceShape.cpp src/cpp/core_engine/CharacterGenerator.cpp
    src/cpp/core_engine/CharacterSculpt.cpp
    src/cpp/core_engine/CharacterFaceFit.cpp
    src/cpp/core_engine/CharacterPaint.cpp
    src/cpp/core_engine/ModelThumbnail.cpp src/cpp/core_engine/SoftwareRaster.cpp
    src/cpp/core_engine/PMXLoader.cpp)
target_include_directories(TestCharacterSculpt PRIVATE ${JSON_DIR} ${STB_INCLUDE_DIRS})
target_link_libraries(TestCharacterSculpt PRIVATE ilmeee_gltf ufbx stb_impl PkgConfig::SDL3)
target_compile_definitions(TestCharacterSculpt PRIVATE
    ILMEEE_TEST_TEMPLATES="${CMAKE_SOURCE_DIR}/assets/character_templates")

add_executable(TestPhysics test/TestPhysics.cpp src/cpp/core_engine/PhysicsWorld.cpp)
target_link_libraries(TestPhysics PRIVATE glm::glm)

add_executable(TestCinematic test/TestCinematic.cpp
    src/cpp/core_engine/Cinematic.cpp src/cpp/core_engine/SceneFlow.cpp)
target_link_libraries(TestCinematic PRIVATE glm::glm)

add_executable(TestWorldText test/TestWorldText.cpp
    src/cpp/core_engine/WorldText.cpp src/cpp/core_engine/GameUI.cpp
    ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp ${IMGUI_DIR}/imgui_widgets.cpp)
target_include_directories(TestWorldText PRIVATE ${CMAKE_SOURCE_DIR}/include ${IMGUI_DIR})
target_link_libraries(TestWorldText PRIVATE glm::glm)

string(STRIP "${CMAKE_CXX_COMPILER_ARG1}" ILMEEE_CXX_ARG_TRIMMED)
add_executable(MakeWorldTextPreview test/MakeWorldTextPreview.cpp
    src/cpp/core_engine/NativeScripts.cpp src/cpp/core_engine/ScriptWorkspace.cpp)
target_include_directories(MakeWorldTextPreview PRIVATE ${CMAKE_SOURCE_DIR}/include ${JSON_DIR})
target_compile_definitions(MakeWorldTextPreview PRIVATE ILMEEE_ENGINE_ROOT="${CMAKE_SOURCE_DIR}"
    ILMEEE_SCRIPT_COMPILER="${CMAKE_CXX_COMPILER}"
    ILMEEE_SCRIPT_COMPILER_ARG="${ILMEEE_CXX_ARG_TRIMMED}")
target_link_libraries(MakeWorldTextPreview PRIVATE glm::glm pthread ${CMAKE_DL_LIBS})

# Sample scene for the character API, see test/MakeCharacterPreview.cpp.
add_executable(MakeCharacterPreview test/MakeCharacterPreview.cpp
    src/cpp/core_engine/NativeScripts.cpp src/cpp/core_engine/ScriptWorkspace.cpp
    src/cpp/core_engine/CharacterAnimation.cpp src/cpp/core_engine/SkeletalAnimation.cpp
    src/cpp/core_engine/PMXLoader.cpp)
target_include_directories(MakeCharacterPreview PRIVATE ${CMAKE_SOURCE_DIR}/include ${JSON_DIR}
    ${GTK3_INCLUDE_DIRS} ${LIBNOTIFY_INCLUDE_DIRS})
target_compile_definitions(MakeCharacterPreview PRIVATE ILMEEE_ENGINE_ROOT="${CMAKE_SOURCE_DIR}"
    ILMEEE_SCRIPT_INCLUDE="${CMAKE_SOURCE_DIR}/include"
    ILMEEE_SCRIPT_COMPILER="${CMAKE_CXX_COMPILER}"
    ILMEEE_SCRIPT_COMPILER_ARG="${ILMEEE_CXX_ARG_TRIMMED}")
target_link_libraries(MakeCharacterPreview PRIVATE glm::glm PkgConfig::SDL3 pthread ${CMAKE_DL_LIBS}
    ${GTK3_LIBRARIES} ${LIBNOTIFY_LIBRARIES})

# Sample game with one scene per horror feature, see test/MakeHorrorDemo.cpp.
add_executable(MakeHorrorDemo test/MakeHorrorDemo.cpp
    src/cpp/core_engine/NativeScripts.cpp src/cpp/core_engine/ScriptWorkspace.cpp)
target_include_directories(MakeHorrorDemo PRIVATE ${CMAKE_SOURCE_DIR}/include ${JSON_DIR}
    ${GTK3_INCLUDE_DIRS} ${LIBNOTIFY_INCLUDE_DIRS})
target_compile_definitions(MakeHorrorDemo PRIVATE ILMEEE_ENGINE_ROOT="${CMAKE_SOURCE_DIR}"
    ILMEEE_SCRIPT_INCLUDE="${CMAKE_SOURCE_DIR}/include"
    ILMEEE_SCRIPT_COMPILER="${CMAKE_CXX_COMPILER}"
    ILMEEE_SCRIPT_COMPILER_ARG="${ILMEEE_CXX_ARG_TRIMMED}")
target_link_libraries(MakeHorrorDemo PRIVATE glm::glm PkgConfig::SDL3 pthread ${CMAKE_DL_LIBS}
    ${GTK3_LIBRARIES} ${LIBNOTIFY_LIBRARIES})

# Sample corridor scene for scene fog, see test/MakeFogPreview.cpp.
add_executable(MakeFogPreview test/MakeFogPreview.cpp)
target_include_directories(MakeFogPreview PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(MakeFogPreview PRIVATE ILMEEE_ENGINE_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(MakeFogPreview PRIVATE glm::glm)

# Toilets and bookshelves, three seeds each, clean and worn: see
# test/MakePropShowcase.cpp.
add_executable(MakePropShowcase test/MakePropShowcase.cpp ${ILMEEE_ENVGEN_SOURCES})
target_include_directories(MakePropShowcase PRIVATE ${CMAKE_SOURCE_DIR}/include ${JSON_DIR}
    ${STB_INCLUDE_DIRS})
target_compile_definitions(MakePropShowcase PRIVATE ILMEEE_ENGINE_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(MakePropShowcase PRIVATE glm::glm ilmeee_gltf stb_impl pthread)

add_executable(TestMedia test/TestMedia.cpp
    src/cpp/core_engine/AudioEngine.cpp
    src/cpp/core_engine/AudioFx.cpp
    src/cpp/core_engine/VideoDecoder.cpp
    src/cpp/core_engine/MediaHttp.cpp)
target_include_directories(TestMedia PRIVATE ${STB_INCLUDE_DIRS}
    ${FFMPEG_INCLUDE_DIRS})
target_compile_definitions(TestMedia PRIVATE ILMEEE_HAS_FFMPEG)
target_link_libraries(TestMedia PRIVATE PkgConfig::SDL3 ${FFMPEG_LIBRARIES}
    stb_impl pthread curl)

add_executable(TestMovementScripts test/TestMovementScripts.cpp
    src/cpp/core_engine/MovementScript.cpp)
target_link_libraries(TestMovementScripts PRIVATE glm::glm)

add_executable(TestColliderGizmo test/TestColliderGizmo.cpp
    src/cpp/ui/ColliderGizmoPrefs.cpp)
target_link_libraries(TestColliderGizmo PRIVATE glm::glm)

add_executable(TestScriptWorkspace test/TestScriptWorkspace.cpp
    src/cpp/core_engine/ScriptWorkspace.cpp)
target_include_directories(TestScriptWorkspace PRIVATE ${JSON_DIR})
target_link_libraries(TestScriptWorkspace PRIVATE pthread)

add_executable(TestScriptApiDocs test/TestScriptApiDocs.cpp
    src/cpp/core_engine/ScriptApiDocs.cpp)
target_include_directories(TestScriptApiDocs PRIVATE ${CMAKE_SOURCE_DIR}/include ${JSON_DIR})
target_compile_definitions(TestScriptApiDocs PRIVATE
    ILMEEE_SCRIPT_INCLUDE="${CMAKE_SOURCE_DIR}/include")

add_executable(TestNativeScripts test/TestNativeScripts.cpp
    src/cpp/core_engine/NativeScripts.cpp src/cpp/core_engine/ScriptWorkspace.cpp)
target_include_directories(TestNativeScripts PRIVATE ${JSON_DIR})
target_link_libraries(TestNativeScripts PRIVATE pthread ${CMAKE_DL_LIBS} glm::glm)
target_compile_definitions(TestNativeScripts PRIVATE
    ILMEEE_SCRIPT_INCLUDE="${CMAKE_SOURCE_DIR}/include"
    ILMEEE_SCRIPT_COMPILER="${CMAKE_CXX_COMPILER}"
    ILMEEE_SCRIPT_COMPILER_ARG="${ILMEEE_CXX_ARG_TRIMMED}")

add_executable(TestGameBuild test/TestGameBuild.cpp
    src/cpp/core_engine/AnimationController.cpp src/cpp/core_engine/SkeletalAnimation.cpp
    src/cpp/core_engine/NativeScripts.cpp src/cpp/core_engine/ScriptWorkspace.cpp
    src/cpp/core_engine/GameBuilder.cpp
    src/cpp/core_engine/Cinematic.cpp src/cpp/core_engine/SceneFlow.cpp
    src/cpp/core_engine/ModelDependencies.cpp
    src/cpp/core_engine/PMXLoader.cpp)
target_include_directories(TestGameBuild PRIVATE ${CMAKE_SOURCE_DIR}/include
    ${GTK3_INCLUDE_DIRS} ${LIBNOTIFY_INCLUDE_DIRS})
target_link_libraries(TestGameBuild PRIVATE glm::glm ufbx ilmeee_gltf ${GTK3_LIBRARIES}
    ${LIBNOTIFY_LIBRARIES} pthread ${CMAKE_DL_LIBS} PkgConfig::SDL3)
target_include_directories(TestGameBuild PRIVATE ${JSON_DIR})
target_compile_definitions(TestGameBuild PRIVATE
    ILMEEE_SCRIPT_INCLUDE="${CMAKE_SOURCE_DIR}/include"
    ILMEEE_SCRIPT_COMPILER="${CMAKE_CXX_COMPILER}"
    ILMEEE_SCRIPT_COMPILER_ARG="${ILMEEE_CXX_ARG_TRIMMED}")

# IlmeeePlayer — the runtime a built game ships with. Only the engine pieces
# that load, draw and play a scene: no editor UI, no IPC. FFmpeg is linked
# for Video Player components and non-wav/ogg audio (the Android build of
# the same sources goes without).
add_executable(IlmeeePlayer
    src/cpp/core_engine/WorldText.cpp
    src/cpp/core_engine/WorldTextRuntime.cpp
    src/cpp/core_engine/SkeletalAnimation.cpp
    src/cpp/core_engine/AnimationRuntime.cpp
    src/cpp/core_engine/CharacterAnimation.cpp
    src/cpp/core_engine/SpringBone.cpp
    src/cpp/core_engine/CharacterGenerator.cpp src/cpp/core_engine/CharacterSculpt.cpp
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
    ${LIBNOTIFY_INCLUDE_DIRS}
    ${STB_INCLUDE_DIRS}
    ${FFMPEG_INCLUDE_DIRS}
)
target_compile_definitions(IlmeeePlayer PRIVATE ILMEEE_HAS_FFMPEG)
target_link_libraries(IlmeeePlayer PRIVATE pthread ${CMAKE_DL_LIBS})
target_link_libraries(IlmeeePlayer PRIVATE
    PkgConfig::SDL3
    Vulkan::Vulkan
    KTX::ktx
    glm::glm
    ufbx
    ilmeee_gltf
    ${FFMPEG_LIBRARIES}
    ${GTK3_LIBRARIES}
    curl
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

# VR camera maths and the simulator runner; no headset or runtime needed.
add_executable(TestXr test/TestXr.cpp src/cpp/xr/XrSimulator.cpp)
target_link_libraries(TestXr PRIVATE ilmeee_net glm::glm)

# Spawns the real HandlerIlmeeeEngine; needs a display (run under xvfb-run).
add_executable(TestEngineIpc test/net/TestEngineIpc.cpp)
target_link_libraries(TestEngineIpc PRIVATE ilmeee_net)
add_dependencies(TestEngineIpc HandlerIlmeeeEngine IlmeeeEditor IlmeeeEngine)

# Create executable
# add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
# add_compile_definitions(__STDC_WANT_LIB_EXT1__=0)
add_executable(${PROJECT_NAME} ${HEADERS_MAIN_PROJECT} ${SOURCES} ${GLAD_4} ${IMGUI_SOURCES} ${NFD_LIB})
target_compile_definitions(${PROJECT_NAME} PRIVATE
    ILMEEE_SCRIPT_INCLUDE="${CMAKE_SOURCE_DIR}/include"
    ILMEEE_SCRIPT_COMPILER="${CMAKE_CXX_COMPILER}"
    ILMEEE_SCRIPT_COMPILER_ARG="${ILMEEE_CXX_ARG_TRIMMED}")
target_link_libraries(${PROJECT_NAME} PRIVATE ${CMAKE_DL_LIBS})
# target_link_options(${PROJECT_NAME} PRIVATE -mconsole)
add_executable(TestBackground ${SOURCE_TEST} ${GLAD_4} ${IMGUI_SOURCES})
if(WIN32)
    target_link_options(TestBackground PRIVATE -mconsole)
endif()

# add_executable(TestGLSL ${SOURCE_TEST_GLSL} ${GLAD_4} ${IMGUI_SOURCES})
# target_link_options(TestGLSL PRIVATE -mconsole)

add_library(IlmeeeEngine SHARED res/IlmeeeEngine.rc ${SOURCES_CORE})
# target_link_options(IlmeeeEngine PRIVATE -mconsole)
add_definitions(-DILMEEEENGINE_EXPORTS)
set_target_properties(IlmeeeEngine PROPERTIES POSITION_INDEPENDENT_CODE ON)
# Define GAMEENGINE_EXPORTS when building the DLL
target_compile_definitions(IlmeeeEngine PRIVATE GAMEENGINE_EXPORTS)

add_executable(HandlerIlmeeeEngine ${SOURCE_HANDLER})
# target_link_options(HandlerIlmeeeEngine PRIVATE -mconsole)

add_executable(IlmeeeHub
    src/cpp/Hub.cpp
    src/cpp/hub/HubIcons.cpp
    res/resources.rc
    ${NFD_LIB}
    ${IMGUI_SOURCES}
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    ${ICON_SOURCE}
    ${JSON}
    ${GLAD_4}
)
target_include_directories(IlmeeeHub PRIVATE ${CMAKE_SOURCE_DIR}/vendor/nanosvg)
# target_link_options(IlmeeeHub PRIVATE -mconsole)
# Set properties for the DLL
set_target_properties(IlmeeeEngine PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    VERSION ${PROJECT_VERSION}
    SOVERSION 1
    OUTPUT_NAME "IlmeeeEngine"
)

include_directories(
    ${GTK3_INCLUDE_DIRS}
    include/
)

add_library(IlmeeeEditor SHARED ${NFD_LIB} src/cpp/core_engine/core_editor/IlmeeeEditor.cpp res/IlmeeeEditor.rc ${SOURCES_CORE_EDITOR} ${IMGUI_SOURCES} ${JSON} ${GLAD_4})
# target_link_options(IlmeeeEditor PRIVATE -mconsole)
# Define macro untuk export symbols
add_definitions(-DILMEEEDITOR_EXPORTS)
set_target_properties(IlmeeeEditor PROPERTIES POSITION_INDEPENDENT_CODE ON)
# Define GAMEENGINE_EXPORTS when building the DLL
target_compile_definitions(IlmeeeEditor PRIVATE ILMEEEDITOR_EXPORTS)
# Set properties for the DLL
message(STATUS "Vieport Source : ${VIEWPORT_SOURCES}")
add_executable(ViewPort3D vendor/nfd/src/nfd_gtk.cpp ${VIEWPORT_SOURCES} ${IMGUI_SOURCES})

set_target_properties(IlmeeeEditor PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    VERSION ${PROJECT_VERSION}
    SOVERSION 1
    OUTPUT_NAME "IlmeeeEditor"
    POSITION_INDEPENDENT_CODE ON
)

cmake_policy(SET CMP0072 NEW) # Prefer GLVND
set(OpenGL_GL_PREFERENCE "GLVND")
find_package(OpenGL REQUIRED)
find_package(GLEW REQUIRED)
find_package(Vulkan REQUIRED)
# find_package(GLFW3 REQUIRED)
# set(Vulkan_DIR "${VULKAN_SDK}/lib/cmake/VulkanLoader")

# Global Include directory
include_directories(${OpenCL_INCLUDE_DIRS})

# Include directories
target_include_directories(${PROJECT_NAME} PRIVATE
    # Project directories
    ${CMAKE_SOURCE_DIR}/vendor/nanosvg
    # Custom/third-party libraries
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    include/nfd/include
    ${JSON_DIR}
    ${NFD_INCLUDE_DIR}
    ${GLAD_4_DIR}/include
    ${CMAKE_SOURCE_DIR}/include/vulkan
    ${LIBNOTIFY_INCLUDE_DIRS}
    ${XCB_INCLUDE_DIRS}
    ${X11_INCLUDE_DIRS}
    ${FFMPEG_INCLUDE_DIRS}
    ${STB_INCLUDE_DIRS}
    /usr/include/discord
    /usr/local/include/discord
)

# Search for Discord Game SDK header in Nix store or standard paths
find_path(DISCORD_SDK_INCLUDE_DIR discord_game_sdk.h
    PATHS
    $ENV{DISCORD_SDK_DEV_PATH}/lib/include
    $ENV{DISCORD_SDK_PATH}/lib/include
    $ENV{DISCORD_SDK_PATH}/include
    /usr/include/discord
    /usr/local/include/discord
)

if(DISCORD_SDK_INCLUDE_DIR)
    target_include_directories(${PROJECT_NAME} PRIVATE ${DISCORD_SDK_INCLUDE_DIR})
endif()

# Find the Discord Game SDK library
find_library(DISCORD_SDK_LIBRARY NAMES discord_game_sdk discord_game_sdk.so
    PATHS
    $ENV{DISCORD_SDK_PATH}/lib
    /usr/lib
    /usr/local/lib
)

if(DISCORD_SDK_LIBRARY AND NOT TARGET discord-gamesdk)
    add_library(discord-gamesdk SHARED IMPORTED)
    set_target_properties(discord-gamesdk PROPERTIES
        IMPORTED_LOCATION "${DISCORD_SDK_LIBRARY}"
    )
    if(DISCORD_SDK_INCLUDE_DIR)
        set_target_properties(discord-gamesdk PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${DISCORD_SDK_INCLUDE_DIR}"
        )
    endif()
endif()


target_include_directories(TestBackground PRIVATE
    # ${SDL2_DIR}/include
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${CMAKE_SOURCE_DIR}/include/ui
    ${CMAKE_SOURCE_DIR}/include/core_engine
    # ${FFMPEG_DIR}
    # ${STB}
    ${GLFW}/include
    ${GLES2}
    opengl32
    gdi32
    Vulkan
    # ${VULKAN_DIR}
    ${GLAD_4_DIR}/include
    # GLES2
    # GLEW

)

# target_include_directories(TestGLSL PRIVATE
#     ${CMAKE_SOURCE_DIR}/vendor/nanosvg
#     ${IMGUI_DIR}
#     ${IMGUI_DIR}/backends
#     ${CMAKE_SOURCE_DIR}/include/ui
#     ${CMAKE_SOURCE_DIR}/include/core_engine
#     ${NFD_INCLUDE_DIR}
#     ${JSON_DIR}
#     ${GLAD_4_DIR}/include
# )

target_include_directories(HandlerIlmeeeEngine PRIVATE
    # ${DLFCN}/src
    ${GTK3_INCLUDE_DIRS}
    ${CMAKE_SOURCE_DIR}/include/core_engine
)

target_include_directories(IlmeeeEngine PUBLIC
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include/core_engine/core>
    $<INSTALL_INTERFACE:include/core_engine/core>
)

target_include_directories(IlmeeeEditor PUBLIC
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include/core_engine/core_editor>
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/vendor/nanosvg>
    $<BUILD_INTERFACE:${IMGUI_DIR}>
    $<BUILD_INTERFACE:${IMGUI_DIR}/backends>
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include/ui>
    $<BUILD_INTERFACE:${NFD_INCLUDE_DIR}>
    $<BUILD_INTERFACE:${JSON_DIR}>
    $<BUILD_INTERFACE:${GLAD_4_DIR}/include>
    $<BUILD_INTERFACE:${XCB_INCLUDE_DIRS}>
    $<BUILD_INTERFACE:${X11_INCLUDE_DIRS}>
    # Install interface paths
    $<INSTALL_INTERFACE:include/core_engine/core_editor>
    $<INSTALL_INTERFACE:include>
    $<INSTALL_INTERFACE:include/SDL2>
    $<INSTALL_INTERFACE:include/imgui>
    $<INSTALL_INTERFACE:include/FFmpeg>
    $<INSTALL_INTERFACE:include/nfd>
    $<INSTALL_INTERFACE:include/json>
)

target_include_directories(IlmeeeHub PRIVATE
    ${CMAKE_SOURCE_DIR}/vendor/nanosvg
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${CMAKE_SOURCE_DIR}/include/ui
    ${CMAKE_SOURCE_DIR}/include/core_engine
    ${NFD_INCLUDE_DIR}
    ${JSON_DIR}
    ${GLAD_4_DIR}/include
    ${XCB_INCLUDE_DIRS}
    ${X11_INCLUDE_DIRS}
    ${FFMPEG_INCLUDE_DIRS}
    ${GLM_INCLUDE_DIRS}
)

target_include_directories(ViewPort3D PRIVATE
    ${CMAKE_SOURCE_DIR}/include/core_engine
    ${CMAKE_SOURCE_DIR}/include/vulkan
    ${CMAKE_SOURCE_DIR}/include/audio
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${CMAKE_SOURCE_DIR}/include/ui
    ${NFD_INCLUDE_DIR}
    ${GTK3_INCLUDE_DIRS}
    ${LIBNOTIFY_INCLUDE_DIRS}
    ${XCB_INCLUDE_DIRS}
    ${X11_INCLUDE_DIRS}
    ${FFMPEG_INCLUDE_DIRS}
    ${GLM_INCLUDE_DIRS}
)
# Removed forced include of xcb/xcb.h as it causes build failures and is already included where needed.

# First, find this section and modify it:
install(TARGETS IlmeeeEngine
    EXPORT IlmeeeEngineTargets    # Add this line
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)

# Then keep your existing export commands:
install(EXPORT IlmeeeEngineTargets
    FILE IlmeeeEngineTargets.cmake
    NAMESPACE IlmeeeEngine::
    DESTINATION lib/cmake/IlmeeeEngine
)

export(EXPORT IlmeeeEngineTargets
    FILE "${CMAKE_CURRENT_BINARY_DIR}/IlmeeeEngineTargets.cmake"
    NAMESPACE IlmeeeEngine::
)
# Install headers files
install(FILES ${headers_CORE} DESTINATION include)

include(CMakePackageConfigHelpers)
set(CONFIG_INSTALL_DIR lib/cmake/IlmeeeEngine)

# Generate the config file
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/IlmeeeEngineConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/IlmeeeEngineConfig.cmake
    INSTALL_DESTINATION ${CONFIG_INSTALL_DIR}
    PATH_VARS CONFIG_INSTALL_DIR
)

# Generate the version file
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/IlmeeeEngineConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

# Install the config files
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/IlmeeeEngineConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/IlmeeeEngineConfigVersion.cmake
    DESTINATION ${CONFIG_INSTALL_DIR}
)

# First, find this section and modify it:
install(TARGETS IlmeeeEditor
    EXPORT IlmeeeEditorTargets    # Add this line
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)

install(EXPORT IlmeeeEditorTargets
    FILE IlmeeeEditorTargets.cmake
    NAMESPACE IlmeeeEditor::
    DESTINATION lib/cmake/IlmeeeEditor
)

export(EXPORT IlmeeeEditorTargets
    FILE "${CMAKE_CURRENT_BINARY_DIR}/IlmeeeEditorTargets.cmake"
    NAMESPACE IlmeeeEditor::
)

# Install headers files
install(FILES ${headers_CORE_EDITOR} DESTINATION include)

include(CMakePackageConfigHelpers)
set(CONFIG_INSTALL_DIR lib/cmake/IlmeeeEditor)

# Generate the config file
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/IlmeeeEditorConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/IlmeeeEditorConfig.cmake
    INSTALL_DESTINATION ${CONFIG_INSTALL_DIR}
    PATH_VARS CONFIG_INSTALL_DIR
)

# Generate the version file
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/IlmeeeEditorConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

# Install the config files
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/IlmeeeEditorConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/IlmeeeEditorConfigVersion.cmake
    DESTINATION ${CONFIG_INSTALL_DIR}
)

# Documentation (optional)
find_package(Doxygen)
if(DOXYGEN_FOUND)
    option(BUILD_DOCUMENTATION "Create and install the HTML based API documentation (requires Doxygen)" ${DOXYGEN_FOUND})

    if(BUILD_DOCUMENTATION)
        set(DOXYGEN_IN ${CMAKE_CURRENT_SOURCE_DIR}/docs/Doxyfile.in)
        set(DOXYGEN_OUT ${CMAKE_CURRENT_BINARY_DIR}/Doxyfile)

        configure_file(${DOXYGEN_IN} ${DOXYGEN_OUT} @ONLY)

        add_custom_target(doc_doxygen ALL
            COMMAND ${DOXYGEN_EXECUTABLE} ${DOXYGEN_OUT}
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            COMMENT "Generating API documentation with Doxygen"
            VERBATIM
        )

        install(DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/html DESTINATION share/doc)
    endif()
endif()

# Print build information
message(STATUS "=== GameEngine Build Configuration ===")
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATIS "OpenGL version: ${OPENGL_VERSION}")
message(STATUS "C++ standard: ${CMAKE_CXX_STANDARD}")
message(STATUS "Build example: ${BUILD_EXAMPLE}")
message(STATUS "Build tests: ${BUILD_TESTS}")
message(STATUS "Build documentation: ${BUILD_DOCUMENTATION}")
message(STATUS "=====================================")

# CPack configuration for creating installers
include(CPack)
set(CPACK_PACKAGE_NAME "GameEngine")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "A simple game engine library")
set(CPACK_PACKAGE_VENDOR "Hylmi inc.")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_RESOURCE_FILE_README "${CMAKE_CURRENT_SOURCE_DIR}/README.md")

if(WIN32)
    set(CPACK_GENERATOR "NSIS;ZIP")
else()
    set(CPACK_GENERATOR "TGZ")
endif()

target_compile_definitions(${PROJECT_NAME} PRIVATE ILMEEE_HAS_FFMPEG)
if(OPUS_FOUND)
    target_compile_definitions(${PROJECT_NAME} PRIVATE ILMEEE_HAS_OPUS)
    target_link_libraries(${PROJECT_NAME} PRIVATE PkgConfig::OPUS)
    message(STATUS "Voice chat: Opus ${OPUS_VERSION}")
else()
    message(STATUS "Voice chat: libopus not found, ADPCM only")
endif()

# Link libraries
target_link_libraries(${PROJECT_NAME} PRIVATE
    ilmeee_net
    PkgConfig::SDL3
    Vulkan::Vulkan
    KTX::ktx
    ${FFMPEG_LIBRARIES}
    glfw
    ${GTK3_LIBRARIES}
    glm::glm
    OpenCL::OpenCL
    dl
    pthread
    discord-gamesdk
    curl
    ufbx
    ilmeee_gltf
)

target_link_libraries(TestBackground PRIVATE
    PkgConfig::SDL3
    Vulkan::Vulkan
    OpenGL::GL
    glfw
    dl
    pthread
)

# target_link_libraries(TestGLSL PRIVATE
#     PkgConfig::SDL3
#     Vulkan::Vulkan
#     OpenGL::GL
#     ${FFMPEG_LIBRARIES}
#     glfw
# )

target_link_libraries(ViewPort3D PRIVATE
    PkgConfig::SDL3
    Vulkan::Vulkan
    KTX::ktx
    ${FFMPEG_LIBRARIES}
    ${GTK3_LIBRARIES}
    ${LIBNOTIFY_LIBRARIES}
    ${XCB_LIBRARIES}
    ${X11_LIBRARIES}
    glm::glm
)

target_link_libraries(HandlerIlmeeeEngine PRIVATE
    PkgConfig::SDL3
    Vulkan::Vulkan
    ${GTK3_LIBRARIES}
)

target_link_libraries(IlmeeeHub PRIVATE
    PkgConfig::SDL3
    Vulkan::Vulkan
    OpenGL::GL
    ${FFMPEG_LIBRARIES}
    ${GTK3_LIBRARIES}
    ${XCB_LIBRARIES}
    ${X11_LIBRARIES}
    glm::glm
    ilmeee_net
    dl
    pthread
)

target_link_libraries(IlmeeeEditor PRIVATE
    ilmeee_net
    PkgConfig::SDL3
    Vulkan::Vulkan
    OpenGL::GL
    ${GTK3_LIBRARIES}
    ${XCB_LIBRARIES}
    ${X11_LIBRARIES}
)

# ---------------------------------------------------------------------------
# Consistent linking + installable tree (/opt/ilmeeeengine by default)
# ---------------------------------------------------------------------------
set(ILMEEE_RUNTIME_TARGETS
    ${PROJECT_NAME}          # GameEngineSDL
    IlmeeePlayer             # runtime copied into every built game
    IlmeeeHub
    HandlerIlmeeeEngine
    ViewPort3D
    TestBackground
)
set(ILMEEE_LIBRARY_TARGETS
    IlmeeeEngine
    IlmeeeEditor
)

# Every binary and library gets the same output layout and the same RPATH,
# so anything in bin/ resolves anything in lib/ without env vars.
foreach(_t IN LISTS ILMEEE_RUNTIME_TARGETS ILMEEE_LIBRARY_TARGETS)
    if(TARGET ${_t})
        set_target_properties(${_t} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
            ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
            BUILD_RPATH   "${CMAKE_BINARY_DIR}/lib"
            INSTALL_RPATH "$ORIGIN:$ORIGIN/../lib"
            INSTALL_RPATH_USE_LINK_PATH OFF
            SKIP_BUILD_RPATH OFF
            BUILD_WITH_INSTALL_RPATH OFF
        )
    endif()
endforeach()

# One definition of the vendored header-only helpers for everyone, plus the
# system primitives every target needs. Keeping this in one place is what makes
# the link line consistent across binaries and libraries.
foreach(_t IN LISTS ILMEEE_RUNTIME_TARGETS ILMEEE_LIBRARY_TARGETS)
    if(TARGET ${_t})
        target_link_libraries(${_t} PRIVATE dl pthread m stb_impl)
    endif()
endforeach()

# Executables -> <prefix>/bin
foreach(_t IN LISTS ILMEEE_RUNTIME_TARGETS)
    if(TARGET ${_t})
        install(TARGETS ${_t}
            RUNTIME DESTINATION ${ILMEEE_BIN_DIR}
        )
    endif()
endforeach()

# Runtime data the binaries expect next to themselves.
install(DIRECTORY ${CMAKE_SOURCE_DIR}/assets/
    DESTINATION ${ILMEEE_ASSET_DIR}
    USE_SOURCE_PERMISSIONS
)
if(EXISTS ${CMAKE_SOURCE_DIR}/res)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/res/
        DESTINATION ${ILMEEE_SHARE_DIR}/res
        USE_SOURCE_PERMISSIONS
    )
endif()
install(FILES ${CMAKE_SOURCE_DIR}/LICENSE ${CMAKE_SOURCE_DIR}/README.md
    DESTINATION ${ILMEEE_SHARE_DIR}
    OPTIONAL
)
# The editor's portable game build runs these (File > Build > Portable).
install(PROGRAMS
    ${CMAKE_SOURCE_DIR}/scripts/bundle-deps.sh
    ${CMAKE_SOURCE_DIR}/scripts/host-libs.sh
    DESTINATION ${ILMEEE_SHARE_DIR}/scripts
)

# Public headers, mirroring the source tree so #include paths keep working.
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/
    DESTINATION include/ilmeeeengine
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp"
)

# Convenience launchers on the PATH: /usr/local/bin symlinks are left to the
# packager; here we only emit a wrapper-free, relocatable tree.
message(STATUS "Install prefix: ${CMAKE_INSTALL_PREFIX}")
message(STATUS "  bin    -> ${CMAKE_INSTALL_PREFIX}/${ILMEEE_BIN_DIR}")
message(STATUS "  lib    -> ${CMAKE_INSTALL_PREFIX}/${ILMEEE_LIB_DIR}")
message(STATUS "  assets -> ${CMAKE_INSTALL_PREFIX}/${ILMEEE_ASSET_DIR}")

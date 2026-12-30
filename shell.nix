{ pkgs ? import <nixpkgs> {
  config.allowUnfreePredicate = pkg: builtins.elem (pkgs.lib.getName pkg) [
    "discord-gamesdk"
  ];
} }:

pkgs.mkShell {
  stdenv = pkgs.gcc15Stdenv;
  
  nativeBuildInputs = with pkgs; [
    pkg-config
    patchelf
    cmake
    ninja
    gdb
  ];
  
  buildInputs = with pkgs; [
    # Core Libraries
    SDL2
    SDL2_ttf
    sdl3
    glfw
    glew
    glm
    stb
    ktx-tools
    
    # Graphics & Media
    vulkan-loader
    vulkan-headers
    vulkan-validation-layers
    libGL
    libGLU
    ffmpeg
    openxr-loader   # VR: IlmeeePlayer --vr
    libopus         # voice chat codec in realtime collab (optional: ADPCM without it)
    
    # UI & System
    gtk3
    gsettings-desktop-schemas
    libnotify
    xorg.libxcb
    xorg.libX11
    xorg.libXdmcp
    xorg.libXau
    
    # Utilities
    nlohmann_json
    sqlite
    discord-gamesdk
    discord-gamesdk.dev
    curl
    openssl         # wss:// for the realtime collab client (IXWebSocket TLS)

    # Optimizer
    clinfo          # Useful tool to verify OpenCL capabilities
    opencl-headers  # C/C++ OpenCL header files
    ocl-icd         # OpenCL ICD Loader
  ];

  # Essential for Vulkan and OpenGL detection on NixOS
  shellHook = ''
    export VK_LAYER_PATH="${pkgs.vulkan-validation-layers}/share/vulkan/explicit_layer.d"
    export LD_LIBRARY_PATH="${pkgs.vulkan-loader}/lib:${pkgs.lib.makeLibraryPath [ pkgs.libGL pkgs.libGLU pkgs.libnotify pkgs.gtk3 pkgs.discord-gamesdk ]}:$LD_LIBRARY_PATH"
    export XDG_DATA_DIRS="${pkgs.gsettings-desktop-schemas}/share/gsettings-schemas/${pkgs.gsettings-desktop-schemas.name}:${pkgs.gtk3}/share/gsettings-schemas/${pkgs.gtk3.name}''${XDG_DATA_DIRS:+:$XDG_DATA_DIRS}"
    # Headset simulator the editor starts (Windows > VR Preview)
    export ILMEEE_MONADO="${pkgs.monado}"
    export GTK_USE_PORTAL="''${GTK_USE_PORTAL:-1}"
    export DISCORD_SDK_PATH="${pkgs.discord-gamesdk}"
    export DISCORD_SDK_DEV_PATH="${pkgs.discord-gamesdk.dev}"
    # Point the OpenCL loader to your system's ICD profiles
    export OCL_ICD_VENDORS="${pkgs.ocl-icd}/etc/OpenCL/vendors"

    # Symlink compile_commands.json for LSP
    ln -sf build/compile_commands.json compile_commands.json
    
    echo "=== Game Engine Development Environment ==="
    echo "GCC version: $(gcc --version | head -n1)"
    echo "CMake version: $(cmake --version | head -n1)"
    echo "Dependencies loaded: SDL3, GLFW, Vulkan, GTK3, FFmpeg, OpenCL, etc."
  '';
}

# `gz`, Gazebo's command line, made to run from Nix on any Linux:
#
# - GL: the mesa of Gazebo's own nixpkgs, not the system's. A NixOS system's driver
#   (/run/opengl-driver) is built against its own glibc, newer than Gazebo's, and won't load
#   into Gazebo's process: no GLX config, no EGL. Elsewhere (WSL, Ubuntu) Nix programs find
#   no driver at all. This is what nixGL does.
# - GZ_CONFIG_PATH: the vendor packages' share/gz, so `gz sim` and `gz topic` find their
#   libraries' commands.
# - LD_LIBRARY_PATH: the vendor packages' libraries. gz-transport's command helper
#   (`gz topic`) has no RUNPATH to its own library.
{ lib, runCommand, writeShellApplication, closureInfo, mesa, rosPackages }:

let
  jazzy = rosPackages.jazzy;
  roots = [ jazzy.gz-sim-vendor jazzy.gz-tools-vendor jazzy.gz-transport-vendor ];

  # Where the vendor packages keep their libraries and their commands' config
  paths = runCommand "gz-paths" { closure = closureInfo { rootPaths = roots; }; } ''
    vendor=$(grep -- '-ros-jazzy-gz-' $closure/store-paths)
    find -L $vendor -name 'libgz*.so' -printf '%h\n' | sort -u | paste -sd: > libs
    find -L $vendor -path '*/share/gz/*.yaml' -printf '%h\n' | sort -u | paste -sd: > config
    mkdir $out
    cp libs config $out/
  '';
in
writeShellApplication {
  name = "gz";
  text = ''
    GZ_CONFIG_PATH=$(< ${paths}/config)''${GZ_CONFIG_PATH:+:$GZ_CONFIG_PATH}
    # Not the caller's LD_LIBRARY_PATH: what a desktop puts there (alsa, pipewire) is built against
    # the system's glibc, newer than Gazebo's, and stops Gazebo loading its own libraries
    LD_LIBRARY_PATH=${mesa}/lib:$(< ${paths}/libs)
    # WSL: mesa's d3d12 driver reaches the GPU through Windows' libraries
    if [[ -d /usr/lib/wsl/lib ]]; then
      LD_LIBRARY_PATH=$LD_LIBRARY_PATH:/usr/lib/wsl/lib
    fi
    export GZ_CONFIG_PATH LD_LIBRARY_PATH
    export __EGL_VENDOR_LIBRARY_FILENAMES=${mesa}/share/glvnd/egl_vendor.d/50_mesa.json
    export __GLX_VENDOR_LIBRARY_NAME=mesa
    export LIBGL_DRIVERS_PATH=${mesa}/lib/dri
    export GBM_BACKENDS_PATH=${mesa}/lib/gbm
    exec ${jazzy.gz-tools-vendor}/bin/gz "$@"
  '';
  meta.description = "Gazebo's gz, with its own mesa";
}

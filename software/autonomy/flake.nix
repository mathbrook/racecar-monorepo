{
  description = "KSU's driverless stack: its transport, logging and replay, and its stages";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.05";

    # The stack's messages, from this repo's protocols/autonomy
    protos = {
      url = "path:../../protocols/autonomy";
      flake = false;
    };

    # The CAN codec, for the driver's frames on the DAQ bus
    can = {
      url = "path:../../protocols/can";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # software/daq's sources: the path follower, the car's parameters, the tracks and lap
    # plans, SocketCAN. The driver builds them as they are, rather than a copy
    daq = {
      url = "path:../daq";
      flake = false;
    };

    # sim/devices: the device models, shared with every simulation; the driver builds the vehicle
    # parameters from them
    devices = {
      url = "path:../../sim/devices";
      flake = false;
    };
  };

  outputs = { self, nixpkgs, protos, can, daq, devices, ... }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];

      overlay = final: prev: {
        mcap-cpp = final.callPackage ./nix/mcap-cpp.nix { };
        kalman = final.callPackage ./nix/kalman.nix { };
        zenoh-c = final.callPackage ./nix/zenoh-c.nix { };
        zenoh-cpp = final.callPackage ./nix/zenoh-cpp.nix { };
        ksu_autonomy = final.callPackage ./nix/ksu-autonomy.nix {
          inherit protos daq devices;
          revision = self.shortRev or self.dirtyShortRev or "unknown";
        };
        # With the LiDAR cone detector (PCL): the sim's build (big-sim --sensors rendered-lidar)
        ksu_autonomy_lidar = final.ksu_autonomy.override { withLidar = true; };
      };

      forAllSystems = f: nixpkgs.lib.genAttrs systems (system:
        f (import nixpkgs {
          inherit system;
          overlays = [ can.overlays.default overlay ];
        }));
    in
    {
      overlays.default = overlay;

      packages = forAllSystems (pkgs: {
        default = pkgs.ksu_autonomy;
        inherit (pkgs) ksu_autonomy ksu_autonomy_lidar mcap-cpp kalman;
      });

      # The build (its unit tests and smoke test), and the linting: clang-format on the
      # C++, buf lint on the protos. All quick; none runs the sim.
      checks = forAllSystems (pkgs: {
        build = pkgs.ksu_autonomy;
        # The LiDAR detector and its test (PCL): x86 only in CI
        build-lidar = pkgs.ksu_autonomy_lidar;

        clang-format = pkgs.runCommand "ksu-autonomy-clang-format" {
          nativeBuildInputs = [ pkgs.clang-tools ];
          src = pkgs.lib.fileset.toSource {
            root = ./.;
            fileset = pkgs.lib.fileset.unions [
              ./.clang-format
              (pkgs.lib.fileset.fileFilter (f: f.hasExt "cpp" || f.hasExt "hpp") ./.)
            ];
          };
        } ''
          cd $src
          find . -name '*.cpp' -o -name '*.hpp' | xargs clang-format --dry-run -Werror
          touch $out
        '';

        buf-lint = pkgs.runCommand "ksu-autonomy-buf-lint" {
          nativeBuildInputs = [ pkgs.buf ];
        } ''
          export HOME=$TMPDIR
          cd ${protos}
          buf lint
          touch $out
        '';
      });

      devShells = forAllSystems (pkgs: {
        default = pkgs.mkShell {
          inputsFrom = [ pkgs.ksu_autonomy_lidar ];  # PCL too, for -DKSU_AUTONOMY_LIDAR=ON
          packages = [ pkgs.clang-tools pkgs.buf ];
        };
      });

      formatter = forAllSystems (pkgs: pkgs.nixfmt);
    };
}

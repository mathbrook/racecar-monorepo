{
  description = "KSU car computer software: C++ CAN logger, controller, models and virtual car";

  # Prebuilt logger, Python packages and car computer kernels (software/os cache-push.sh)
  nixConfig = {
    extra-substituters = [ "https://mathbrook.cachix.org" ];
    extra-trusted-public-keys = [
      "mathbrook.cachix.org-1:GH6dm1WHKRf7aFFUKHMTyXHPSiLO0QXR1kNKPKTGySI="
    ];
  };

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.05";

    # The DBC per vehicle (spec/cars.toml), from this repo's protocols/can.
    can_pkg_flake = {
      url = "path:../../protocols/can";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # The VCU firmware as a Linux program (its SIL), for checking the controller against
    # the VCU's supervisor in the VM test. On its own nixpkgs, the one it's tested with.
    kms-vcu.url = "path:../../firmware/vcu";

    # The stack's transport and messages, for the plant's cone sensors to publish on (built from
    # these sources: software/autonomy takes this directory the same way)
    autonomy_src = {
      url = "path:../autonomy";
      flake = false;
    };
    autonomy_protos = {
      url = "path:../../protocols/autonomy";
      flake = false;
    };

    # The device models (Cascadia, ACU, the pack ...), the one emulation every simulation uses
    # (protocols/DESIGN.md "One emulation per device"): built into the plant and the BMS sim from
    # these sources
    devices_src = {
      url = "path:../../sim/devices";
      flake = false;
    };

    # kmslap's launch/traction controller, the one the VCU vendors (lib/vcu_control): the Pi's slip
    # control builds from the same source, not a copy
    vcu_control_src = {
      url = "path:../../firmware/vcu/lib/vcu_control";
      flake = false;
    };
  };

  outputs = { self, nixpkgs, can_pkg_flake, kms-vcu, autonomy_src, autonomy_protos, vcu_control_src, devices_src, ... }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];

      # The cars protocols/can builds a DBC for (car_<vehicle>.dbc); one C++ logger build each.
      cars = (builtins.fromTOML (builtins.readFile "${can_pkg_flake}/spec/cars.toml")).cars;
      vehicles = builtins.attrNames cars;
      defaultVehicle = nixpkgs.lib.findFirst (v: cars.${v}.default or false) (builtins.head vehicles) vehicles;
      perVehicle = f: nixpkgs.lib.genAttrs vehicles f;

      my_overlays = [
        (final: prev: {
          foxglove-sdk = final.callPackage ./nix/foxglove-sdk.nix { };
          # zenoh 1.10.1 for the stack's transport: nixpkgs' pin here has an older one
          zenoh-c = final.callPackage "${autonomy_src}/nix/zenoh-c.nix" { };
          zenoh-cpp = final.callPackage "${autonomy_src}/nix/zenoh-cpp.nix" { };
          ksu_can = perVehicle (vehicle: final.callPackage ./nix/vehicle-can.nix { inherit vehicle; });
          ksu_can_default_vehicle = defaultVehicle;
          ksu_daq = perVehicle (vehicle: final.callPackage ./nix/ksu-daq-cpp.nix {
            inherit vehicle;
            autonomySrc = autonomy_src;
            autonomyProtos = autonomy_protos;
            vcuControlSrc = vcu_control_src;
            devicesSrc = devices_src;
            daqRev = self.shortRev or self.dirtyShortRev or "unknown";
            # The DBC is in this repo (protocols/can), so its revision is the repo's
            dbcRev = can_pkg_flake.shortRev or self.shortRev or self.dirtyShortRev or "unknown";
          });
          pythonPackagesExtensions = prev.pythonPackagesExtensions ++ [
            (import ./nix/python-packages.nix { inherit (final) fetchgit; })
          ];
        })
        can_pkg_flake.overlays.default
      ];

      forAllSystems = f: nixpkgs.lib.genAttrs systems (system:
        f (import nixpkgs {
          inherit system;
          overlays = [ self.overlays.default ];
        }));
    in {

      overlays.default = nixpkgs.lib.composeManyExtensions my_overlays;

      # The C++ logger and controller as systemd services; brings the overlay with it.
      nixosModules.default = {
        imports = [ ./cpp-module.nix ];
        nixpkgs.overlays = [ self.overlays.default ];
      };

      packages = forAllSystems (pkgs: {
        inherit (pkgs) can_pkg foxglove-sdk;
        default = pkgs.ksu_daq.${defaultVehicle};
        ksu_daq = pkgs.ksu_daq.${defaultVehicle};
        virtual-car = pkgs.callPackage ./nix/virtual-car.nix { ksu_daq = pkgs.ksu_daq.${defaultVehicle}; };
      }
      // nixpkgs.lib.mapAttrs' (vehicle: pkg: nixpkgs.lib.nameValuePair "ksu-can-${vehicle}" pkg) pkgs.ksu_can
      // nixpkgs.lib.mapAttrs' (vehicle: pkg: nixpkgs.lib.nameValuePair "ksu_daq-${vehicle}" pkg) pkgs.ksu_daq);

      # Every vehicle's build runs its unit tests; the VM test needs KVM, so only where the
      # laptops are
      checks = forAllSystems (pkgs:
        nixpkgs.lib.mapAttrs' (vehicle: pkg: nixpkgs.lib.nameValuePair "ksu_daq-${vehicle}" pkg) pkgs.ksu_daq
        // nixpkgs.lib.optionalAttrs (pkgs.stdenv.hostPlatform.system == "x86_64-linux") {
          vm-test = pkgs.callPackage ./nix/vm-test.nix { vcu-sil = kms-vcu.packages.x86_64-linux.sil; };
        });

      devShells = forAllSystems (pkgs: {
        default = pkgs.mkShell {
          name = "ksu_daq";
          packages = with pkgs; [
            jq
            can_pkg
            cmake
            can-utils
            protobuf
          ];
          shellHook = ''
            export DBC_PATH=${pkgs.can_pkg}
          '';
        };
      });
    };
}

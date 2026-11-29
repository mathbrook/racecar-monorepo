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

    # The DBC per vehicle (vehicles.json), from this repo's protocols/can.
    can_pkg_flake = {
      url = "path:../../protocols/can";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # The VCU firmware as a Linux program (its SIL), for checking the controller against
    # the VCU's supervisor in the VM test. On its own nixpkgs, the one it's tested with.
    kms-vcu.url = "path:../../firmware/vcu";
  };

  outputs = { self, nixpkgs, can_pkg_flake, kms-vcu, ... }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];

      # The cars protocols/can builds a DBC for (car_<vehicle>.dbc); one C++ logger build each.
      vehiclesJson = (builtins.fromJSON (builtins.readFile "${can_pkg_flake}/gen_tool/vehicles.json")).vehicles;
      vehicles = builtins.attrNames vehiclesJson;
      defaultVehicle = nixpkgs.lib.findFirst (v: vehiclesJson.${v}.default or false) (builtins.head vehicles) vehicles;
      perVehicle = f: nixpkgs.lib.genAttrs vehicles f;

      my_overlays = [
        (final: prev: {
          py_dbc_proto_gen_pkg = final.callPackage ./dbc_proto_gen_script.nix { };
          foxglove-sdk = final.callPackage ./nix/foxglove-sdk.nix { };
          ksu_can = perVehicle (vehicle: final.callPackage ./nix/vehicle-can.nix { inherit vehicle; });
          ksu_can_default_vehicle = defaultVehicle;
          ksu_daq = perVehicle (vehicle: final.callPackage ./nix/ksu-daq-cpp.nix {
            inherit vehicle;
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
        inherit (pkgs) py_dbc_proto_gen_pkg can_pkg foxglove-sdk;
        default = pkgs.ksu_daq.${defaultVehicle};
        ksu_daq = pkgs.ksu_daq.${defaultVehicle};
        ksu_daq_models_py = pkgs.callPackage ./nix/ksu-daq-models-py.nix { };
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
            py_dbc_proto_gen_pkg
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

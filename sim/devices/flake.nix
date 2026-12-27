{
  description = "KSU's device models: one emulation of each device the car has, for every simulation";

  # Same cache and pin as software/daq, which builds these sources into the virtual car
  nixConfig = {
    extra-substituters = [ "https://mathbrook.cachix.org" ];
    extra-trusted-public-keys = [
      "mathbrook.cachix.org-1:GH6dm1WHKRf7aFFUKHMTyXHPSiLO0QXR1kNKPKTGySI="
    ];
  };

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.05";

  outputs = { self, nixpkgs, ... }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in {
      packages = forAllSystems (pkgs: rec {
        # The library and its unit tests (the kmslap parity vectors are daq's: its build runs them)
        default = pkgs.callPackage ./nix/devices.nix { };
        # kmslap (python-data-analysis) calls the same models:
        #   python3.withPackages (ps: [ devices.packages.x86_64-linux.python ])
        python = pkgs.callPackage ./nix/python.nix { };
      });

      checks = forAllSystems (pkgs: {
        inherit (self.packages.${pkgs.stdenv.hostPlatform.system}) default python;
      });

      devShells = forAllSystems (pkgs: {
        default = pkgs.mkShell {
          inputsFrom = [ self.packages.${pkgs.stdenv.hostPlatform.system}.default ];
        };
      });
    };
}

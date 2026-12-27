{
  description = "KSU racecar: CAN protocols, firmware, car computer software and analysis";

  # The projects' own caches (software/daq, software/os use the same one)
  nixConfig = {
    extra-substituters = [ "https://mathbrook.cachix.org" ];
    extra-trusted-public-keys = [
      "mathbrook.cachix.org-1:GH6dm1WHKRf7aFFUKHMTyXHPSiLO0QXR1kNKPKTGySI="
    ];
  };

  # Each project keeps its own flake and nixpkgs pin; this one only gathers
  # them. Its own tools come from daq's nixpkgs rather than another pin.
  inputs = {
    can.url = "path:./protocols/can";
    vcu.url = "path:./firmware/vcu";
    daq.url = "path:./software/daq";
    os.url = "path:./software/os";
    autonomy.url = "path:./software/autonomy";
    devices = {
      url = "path:./sim/devices";
      inputs.nixpkgs.follows = "nixpkgs";
    };
    nixpkgs.follows = "daq/nixpkgs";
  };

  outputs = { self, nixpkgs, can, vcu, daq, os, autonomy, devices, ... }:
    let
      system = "x86_64-linux";
      pkgs = nixpkgs.legacyPackages.${system};
      prefixed = prefix: nixpkgs.lib.mapAttrs' (n: v: nixpkgs.lib.nameValuePair "${prefix}-${n}" v);
      cars = (builtins.fromTOML (builtins.readFile "${can}/spec/cars.toml")).cars;
      defaultVehicle = nixpkgs.lib.findFirst (v: cars.${v}.default or false) (builtins.head (builtins.attrNames cars)) (builtins.attrNames cars);
      # The big sim's car: cars.toml's sim_default (the next-gen 4WD), else the default
      simVehicle = nixpkgs.lib.findFirst (v: cars.${v}.sim_default or false) defaultVehicle (builtins.attrNames cars);
      bigSim = vehicle: pkgs.callPackage ./sim/big-sim.nix {
        inherit vehicle;
        ksu_daq = daq.packages.${system}."ksu_daq-${vehicle}";
        vcu-sil = vcu.packages.${system}."sil-${vehicle}";
        # With the LiDAR cone detector (PCL), for --sensors rendered-lidar
        ksu_autonomy = autonomy.packages.${system}.ksu_autonomy_lidar;
      };
    in
    {
      # Everything CI builds that Nix can, in one place: `nix flake check`.
      # Not here: PlatformIO's tests and builds, the SIL e2e and Renode tests,
      # and analysis's pytest (they run in each project's devshell), and the
      # aarch64 boards (built on the remote builder; see software/os).
      #
      # os-virtual here differs from `nix build ./software/os#virtual` only in
      # the logger's revision stamp: two inputs deep (here -> os -> daq), Nix
      # gives daq no git revision, so it reads "unknown". Build car images
      # from software/os, where it's the repo's revision.
      checks.${system} = {
        can-dbc = can.packages.${system}.default;
        can-codec = can.packages.${system}.codec-test;
        can-python = can.packages.${system}.python;
        vcu-sil = vcu.packages.${system}.sil;
        vcu-sil-4wd_dti = vcu.packages.${system}."sil-4wd_dti";
        os-virtual = os.packages.${system}.virtual;
        devices = devices.packages.${system}.default;
        devices-python = devices.packages.${system}.python;
        # The Gazebo world made from each track (sim/gazebo/gen_world.py), checked without Gazebo:
        # nothing rendered runs in CI (sim/AUTONOMY.md)
        gazebo-world = pkgs.runCommand "gazebo-world-test" { nativeBuildInputs = [ pkgs.python3 ]; } ''
          python3 ${./sim/gazebo}/test_gen_world.py ${./software/daq/tracks}
          touch $out
        '';
      } // prefixed "daq" daq.checks.${system}
        // prefixed "autonomy" autonomy.checks.${system};

      # The VCU's firmware driving the virtual car: `nix run .#big-sim` (sim/README.md). One vehicle
      # (spec/cars.toml's sim_default, or big-sim-<vehicle>: big-sim-rwd_emrax for today's car) picks
      # both the SIL VCU and the car computer, and big-sim.nix asserts they were built for it.
      packages.${system} = {
        big-sim = bigSim simVehicle;
      } // nixpkgs.lib.mapAttrs' (v: _: nixpkgs.lib.nameValuePair "big-sim-${v}" (bigSim v))
        # not 4wd_dti: today's car with hubs swapped in, superseded by the next-gen ng_4wd_dti (no
        # plans; its daq and VCU builds stay)
        (nixpkgs.lib.filterAttrs (v: _: v != "4wd_dti" && vcu.packages.${system} ? "sil-${v}"
          && daq.packages.${system} ? "ksu_daq-${v}") cars);

      # The course sweep: generated autocross courses, each scored on the sim's clock (sim/sweep.py)
      apps.${system}.sweep = {
        type = "app";
        program = "${pkgs.writeShellScript "sweep" ''
          export BIG_SIM=${nixpkgs.lib.getExe self.packages.${system}.big-sim}
          export PATH=${nixpkgs.lib.makeBinPath [ pkgs.python3 pkgs.git pkgs.nix ]}:$PATH
          exec python3 ${./sim/sweep.py} "$@"
        ''}";
      };

      # Repo-wide tools. Each project's own devshell is in its directory.
      devShells.${system}.default = pkgs.mkShell {
        packages = [ pkgs.git-lfs pkgs.actionlint pkgs.git-filter-repo pkgs.gitleaks ];
      };

      formatter.${system} = pkgs.nixfmt;
    };
}

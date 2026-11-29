{ pkgs }:

pkgs.stdenv.mkDerivation {
  name = "can_pkg";

  # The generator and the spec it reads (../spec)
  src = pkgs.lib.fileset.toSource {
    root = ../.;
    fileset = pkgs.lib.fileset.unions [ ./. ../spec ];
  };

  buildInputs = [
    (pkgs.python313.withPackages (ps: [ ps.cantools ps.pyyaml ]))
  ];

  # car.dbc: the default car (spec/cars.toml), what the firmware takes; every car's own in
  # vehicles/ (kept out of the top level, which CI's code generators glob)
  installPhase = ''
    mkdir -p $out/vehicles
    python3 gen_tool/vehicles.py --out ./dbc-output
    mv ./dbc-output/car.dbc $out/car.dbc
    mv ./dbc-output/vehicles/*.dbc $out/vehicles/
  '';
}

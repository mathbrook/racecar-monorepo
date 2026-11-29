# Each vehicle's C CAN library, as the firmware uses it: <vehicle>/car.h and
# car.c (a struct per frame, can_obj_car_h_t, and its pack/unpack functions),
# from that vehicle's DBC, which is there too (car.dbc) for whatever talks to
# the firmware (the VCU's Renode fake car). What ksu-ms-dbc's releases had
# as can_lib_<vehicle>.tar.gz:
#
#   nix build .#can_lib && ls result/rwd_emrax
{ runCommand, can_pkg, dbcc }:

runCommand "can_lib" { nativeBuildInputs = [ dbcc ]; } ''
  for dbc in ${can_pkg}/vehicles/car_*.dbc; do
    vehicle=$(basename "$dbc" .dbc); vehicle=''${vehicle#car_}
    # dbcc names its output after the input file
    mkdir -p "$out/$vehicle" work
    install -m644 "$dbc" work/car.dbc
    dbcc -s -o "$out/$vehicle" work/car.dbc
    cp work/car.dbc "$out/$vehicle/"
  done
''

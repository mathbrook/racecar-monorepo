#!/usr/bin/env bash
# nl.sh NAME : recompile, export tabular netlist to ${W}/NAME.csv, compare with baseline
E=${W}/bin/eda.sh; P='C:\Users\Mathewos\Documents\KSUAltium\Vehicle Computer\Vehicle Computer.PrjPcb'
TIMEOUT=600 $E proj_force_recompile "$(nix shell nixpkgs#jq -c jq -nc --arg p "$P" '{project_path:$p}')" >/dev/null
TIMEOUT=600 $E proj_export_netlist "$(nix shell nixpkgs#jq -c jq -nc --arg p "$P" --arg o "C:\\Users\\Mathewos\\Documents\\eda571_$1.csv" '{project_path:$p,net_format:"tabular",output_path:$o}')" | head -c 200; echo
scp -q -F /dev/null -i ~/.ssh/id_ed25519 "mathewos@100.103.248.89:/mnt/c/Users/Mathewos/Documents/eda571_$1.csv" ${W}/$1.csv
nix shell nixpkgs#gawk -c gawk -f ${W}/cmp.awk ${W}/eda571_netlist_before.csv ${W}/$1.csv

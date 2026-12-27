#!/usr/bin/env bash
# nl.sh NAME : recompile, export tabular netlist to $W/NAME.csv, compare with plans/baseline_netlist.csv
. "$(dirname "$0")/../env.sh"
TIMEOUT=600 $E proj_force_recompile "$($JQ -nc --arg p "$P" '{project_path:$p}')" >/dev/null
TIMEOUT=600 $E proj_export_netlist "$($JQ -nc --arg p "$P" --arg o "C:\Users\Mathewos\Documents\eda571_$1.csv" '{project_path:$p,net_format:"tabular",output_path:$o}')" | head -c 200; echo
fetch "eda571_$1.csv" "$W/$1.csv"
gawk -f "$W/cmp.awk" "$W/plans/baseline_netlist.csv" "$W/$1.csv"

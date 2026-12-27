#!/usr/bin/env bash
# dopage.sh WORKDIR PAGEKEY FILENAME SOURCE : copy SOURCE sheet to FILENAME, B template, keep+move PAGEKEY's objects
set -u; cd "$1"; K=$2; N=$3; SRC=$4
E=${W}/bin/eda.sh; D='C:\Users\Mathewos\Documents\KSUAltium\Vehicle Computer'; P="$D\\Vehicle Computer.PrjPcb"
J="nix shell nixpkgs#jq -c jq"
$E sch_save_copy_as "$($J -nc --arg s "$D\\$SRC.SchDoc" --arg t "$D\\$N.SchDoc" --arg p "$P" '{source_path:$s,target_path:$t,add_to_project:$p}')" | head -c 120; echo
$E obj_run_process "$($J -nc --arg p "ObjectKind=Document|FileName=$D\\$N.SchDoc" '{process_name:"WorkspaceManager:OpenObject",parameters:$p}')" >/dev/null
$E sch_sheet_template "$($J -nc --arg f "$D\\$N.SchDoc" --arg t "$D\\KSU_Sheet_B.SchDot" '{action:"set",file_path:$f,template_file:$t}')" | $J -c '{applied,sheet_style}'
S="doc:$D\\$N.SchDoc"
$E obj_delete "$($J -nc --arg s "$S" '{scope:$s,object_type:"eWire",filter:"",confirm_delete_all:true}')" | head -c 60; echo
$J -c --arg k $K '{items:[.[$k].delete[]|select(.object_type!="eWire")],length_units:"mil"}' ops.json > del_$K.json
$J -c --arg k $K '{items:[.[$k].move[]|select(.object_type!="eWire")],length_units:"mil"}' ops.json > mov_$K.json
TIMEOUT=1200 $E obj_delete "$(cat del_$K.json)" | $J -c '{operations_processed,total_deleted}'
TIMEOUT=1200 $E obj_modify "$(cat mov_$K.json)" | $J -c '{operations_processed,total_matched}'
$J -c --arg k $K '[.[$k].move[]|select(.object_type=="eWire")|.set|sub("Vertices=";"")|split(";")|map(split(",")|map(tonumber))| . as $v | range(0;length-1) | {x1:$v[.][0],y1:$v[.][1],x2:$v[.+1][0],y2:$v[.+1][1]}]' ops.json > w_$K.json
echo "segments $($J length w_$K.json)"
nix shell nixpkgs#python3 -c python3 -I ${W}/bin/place.py "$D\\$N.SchDoc" sch_place_wires w_$K.json '{"length_units":"mil"}'
$E app_save_document "$($J -nc --arg f "$D\\$N.SchDoc" '{file_path:$f}')" | head -c 60; echo
echo "DONE $K"

#!/usr/bin/env bash
# blk.sh SHEETNAME BLKJSON : clear the old sheet, B template, place the block layout
. "$(dirname "$0")/../env.sh"; cd "$(dirname "$0")"; DOC="$D\\$1.SchDoc"; S="doc:$DOC"; X='{"length_units":"mil"}'
"$E" app_set_active_document "$("$JQ" -nc --arg f "$DOC" '{file_path:$f}')" >/dev/null
"$E" sch_sheet_template "$("$JQ" -nc --arg f "$DOC" --arg t "$D\\KSU_Sheet_B.SchDot" '{action:"set",file_path:$f,template_file:$t}')" | "$JQ" -c '{applied}'
for t in eSheetSymbol eWire ePort eNetLabel ePowerObject eNoERC eJunction eSchComponent eTextFrame; do TIMEOUT=900 "$E" obj_delete "$("$JQ" -nc --arg s "$S" --arg t $t '{scope:$s,object_type:$t,filter:"",confirm_delete_all:true}')" | "$JQ" -c --arg t $t '{($t):.matched}'; done
"$E" obj_delete "$("$JQ" -nc --arg s "$S" '{scope:$s,object_type:"eRectangle",filter:"OwnerPartId=-1",confirm_delete_all:true}')" | "$JQ" -c '{rect:.matched}'
"$JQ" -c --arg s "$S" '{items:[.items[6].objects[]|select(.OwnerPartId=="-1")|select(.Text|test("\\("))|{scope:$s,object_type:"eLabel",filter:("Text="+.Text)}]}' "$3" > dlab.json
"$E" obj_delete "$(cat dlab.json)" | "$JQ" -c '{headings:.total_deleted}'
for k in sym ent ports wires; do "$JQ" ".$k" "$2" > b_$k.json; done
"$PY" -I ../bin/place.py "$DOC" sch_place_sheet_symbol b_sym.json "$X"
"$PY" -I ../bin/place.py "$DOC" sch_place_sheet_entry b_ent.json "$X"
"$PY" -I ../bin/place.py "$DOC" sch_place_port b_ports.json "$X"
"$PY" -I ../bin/place.py "$DOC" sch_place_wires b_wires.json "$X"

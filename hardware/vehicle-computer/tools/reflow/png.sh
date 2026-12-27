#!/usr/bin/env bash
# png.sh DOCNAME : save the sheet, export it to PNG on the desktop, copy here as pngs/DOCNAME.png
. "$(dirname "$0")/env.sh"; mkdir -p "$W/pngs"
"$E" app_save_document "$("$JQ" -nc --arg f "$D\\$1.SchDoc" '{file_path:$f}')" | head -c 80; echo
TIMEOUT=600 "$E" proj_export_image "$("$JQ" -nc --arg f "$D\\$1.SchDoc" --arg o "C:\\Users\\Mathewos\\Documents\\eda571_$1.png" --arg p "$P" '{document_path:$f,output_path:$o,format:"png",dpi:150,project_path:$p}')" | "$JQ" -c '{success,width_px,error}'
scp -q -F /dev/null -i ~/.ssh/id_ed25519 "mathewos@100.103.248.89:/mnt/c/Users/Mathewos/Documents/eda571_$1.png" "$W/pngs/$1.png" && echo "$W/pngs/$1.png"

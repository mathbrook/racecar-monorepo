#!/usr/bin/env bash
# open.sh DOCNAME : open a project sheet in Altium
. "$(dirname "$0")/env.sh"
"$E" obj_run_process "$("$JQ" -nc --arg p "ObjectKind=Document|FileName=$D\\$1.SchDoc" '{process_name:"WorkspaceManager:OpenObject",parameters:$p}')" | head -c 200; echo

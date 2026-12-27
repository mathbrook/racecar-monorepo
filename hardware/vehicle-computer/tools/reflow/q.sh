#!/usr/bin/env bash
# q.sh DOCNAME OBJTYPE PROPS : obj_query on a sheet, JSON to stdout
. "$(dirname "$0")/env.sh"
"$E" obj_query "$("$JQ" -nc --arg s "doc:$D\\$1.SchDoc" --arg t "$2" --arg p "$3" '{scope:$s,object_type:$t,properties:$p,length_units:"mil"}')"

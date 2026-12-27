#!/usr/bin/env bash
# number.sh : set SheetNumber / SheetTotal on every project sheet, in hierarchy order (block sheet before its pages)
. "$(dirname "$0")/env.sh"; cd "$W"
"$E" proj_list_documents "$("$JQ" -nc --arg p "$P" '{project_path:$p}')" | "$JQ" -r 'select(.document_kind=="SCH")|.file_name' > docs.txt
"$PY" -I - <<'PY' > num.json
import json,re
d=[l.strip() for l in open("docs.txt") if l.strip()]
def key(n):
    m=re.match(r"(\d+)_(\d+)_",n); return (int(n[:2]), int(m.group(2)) if m else 0)
d.sort(key=key); D=__import__("os").environ["D"]
it=[]
for i,n in enumerate(d,1):
    f=D+"\\"+n; it+=[{"file_path":f,"name":"SheetNumber","value":str(i)},{"file_path":f,"name":"SheetTotal","value":str(len(d))}]
print(json.dumps({"items":it})); import sys; print(len(d), d, file=sys.stderr)
PY
"$E" proj_set_document_parameter "$(cat num.json)" | "$JQ" -c '{count,succeeded,failed}'

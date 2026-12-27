BEGIN{FS=","}
{sub(/$/,"")}
FNR==1{f++; next}
{ key=$1"."$2; net=$NF; if(f==1) a[key]=net; else b[key]=net }
END{
 # partition compare: map nets by their sorted pin sets
 for(k in a) A[a[k]]=A[a[k]]" "k; for(k in b) B[b[k]]=B[b[k]]" "k;
 for(n in A){split(A[n],x," "); asort(x); s=""; for(i in x) s=s" "x[i]; SA[s]=n}
 for(n in B){split(B[n],x," "); asort(x); s=""; for(i in x) s=s" "x[i]; SB[s]=n}
 d=0; for(s in SA) if(!(s in SB)){d++; if(d<6) print "only before:", SA[s]}
 e=0; for(s in SB) if(!(s in SA)){e++; if(e<6) print "only after:", SB[s]}
 r=0; for(s in SA) if((s in SB) && SA[s]!=SB[s]){r++; if(r<6) print "renamed:",SA[s],"->",SB[s]}
 print "partition diffs:",d,e,"renamed:",r
}

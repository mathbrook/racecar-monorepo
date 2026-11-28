#!/usr/bin/env bash
# Build the monorepo from the local clones in ~/dev, with full history.
# Safe to re-run: it builds into a fresh <out> each time and never writes to
# the source repos (they're only fetched from).
#
# usage: scripts/import.sh <out> [<stage>]
#   <out>    the new monorepo (must not exist)
#   <stage>  scratch space for per-repo rewrites (default: <out>.stage)
#
# Each repo's history is moved under its directory, its tags are prefixed with
# it, and its branches become <dir>/<branch>:
#   - every local branch (the local clones hold the real progress);
#   - every origin branch with no local counterpart;
#   - origin branches that have diverged from the local one, as <dir>/origin/<branch>.
# main merges each repo's checked-out (active) branch.
set -euo pipefail

out=${1:?usage: import.sh <out> [<stage>]}
stage=${2:-$out.stage}
here=$(cd "$(dirname "$0")/.." && pwd)
src_root=$HOME/dev

# source repo -> directory in the monorepo
repos=(
  "ksu-ms-dbc:protocols/can"
  "kms-vcu:firmware/vcu"
  "ksu-fw-common:firmware/common"
  "ksu_daq:software/daq"
  "ksu_nixos:software/os"
  "python-data-analysis:analysis"
)
# Files in analysis/ above this size go to Git LFS (the cardata CSVs, big notebooks).
lfs_repo=python-data-analysis
lfs_above=1MB

trailer='Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>'

[ -e "$out" ] && { echo "$out exists" >&2; exit 1; }
rm -rf "$stage"; mkdir -p "$stage"

filter_repo=(nix shell nixpkgs#git-filter-repo -c git-filter-repo)
git_lfs=(nix shell nixpkgs#git nixpkgs#git-lfs -c git lfs)

report=$stage/report.txt
: >"$report"

for entry in "${repos[@]}"; do
  repo=${entry%%:*} dir=${entry#*:}
  src=$src_root/$repo tmp=$stage/$repo
  echo ">>> $repo -> $dir"

  {
    echo "== $repo ($dir) active: $(git -C "$src" branch --show-current) $(git -C "$src" rev-parse --short HEAD)"
    echo "uncommitted (not imported):"
    git -C "$src" status --short | sed 's/^/  /'
  } >>"$report"

  git init -q "$tmp"
  refspecs=()
  for b in $(git -C "$src" for-each-ref --format='%(refname:short)' refs/heads); do
    refspecs+=("+refs/heads/$b:refs/heads/$dir/$b")
  done
  for b in $(git -C "$src" for-each-ref --format='%(refname:lstrip=3)' refs/remotes/origin); do
    [ "$b" = HEAD ] && continue
    if ! git -C "$src" show-ref -q --verify "refs/heads/$b"; then
      refspecs+=("+refs/remotes/origin/$b:refs/heads/$dir/$b")
    elif ! git -C "$src" merge-base --is-ancestor "origin/$b" "$b"; then
      refspecs+=("+refs/remotes/origin/$b:refs/heads/$dir/origin/$b")
    fi
  done
  git -C "$tmp" fetch -q --no-tags "$src" "${refspecs[@]}" '+refs/tags/*:refs/tags/*'
  active=$(git -C "$src" branch --show-current)
  git -C "$tmp" symbolic-ref HEAD "refs/heads/$dir/$active"

  # LFS before the move, so .gitattributes lands inside the project directory.
  if [ "$repo" = "$lfs_repo" ]; then
    (cd "$tmp" && "${git_lfs[@]}" migrate import --everything --above="$lfs_above" --yes) >>"$report" 2>&1
    (cd "$tmp" && "${git_lfs[@]}" ls-files --all --name-only) | sort -u | sed 's/^/  lfs: /' >>"$report"
  fi

  (cd "$tmp" && "${filter_repo[@]}" --force --quiet \
    --to-subdirectory-filter "$dir" --tag-rename ":$dir/")
done

# The monorepo: a root commit with the planning files, then one merge per repo.
git init -q -b main "$out"
cp "$here/HANDOFF.md" "$here/PLAN.md" "$out/"
cp -r "$here/scripts" "$out/"
git -C "$out" add -A
git -C "$out" commit -q -m "Monorepo root: plan, handoff, import and baseline scripts

$trailer"

for entry in "${repos[@]}"; do
  repo=${entry%%:*} dir=${entry#*:}
  tmp=$stage/$repo
  git -C "$out" fetch -q "$tmp" '+refs/heads/*:refs/heads/*' '+refs/tags/*:refs/tags/*'
  [ -d "$tmp/.git/lfs/objects" ] && mkdir -p "$out/.git/lfs" && cp -r "$tmp/.git/lfs/objects" "$out/.git/lfs/"
  active=$(git -C "$src_root/$repo" branch --show-current)
  git -C "$out" merge -q --allow-unrelated-histories --no-edit -m "Import $repo ($active) into $dir/

$trailer" "$dir/$active"
done

echo; cat "$report"
echo; git -C "$out" log --oneline --first-parent main
echo "branches: $(git -C "$out" branch | wc -l)  tags: $(git -C "$out" tag | wc -l)"

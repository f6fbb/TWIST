#!/bin/bash
# check-versions.sh - for each command-line decoder (twistd, operad,
# pi4d, cwd): did it change since the last Release (tag vX.Y.Z), and was its
# version (cli/versions.h) raised? Run from the root of the repository,
# after "make" (the CI does it on each push and pull request):
#
#   tools/check-versions.sh [TAG]     TAG: the Release to compare with
#                                     (default: the last vX.Y.Z before HEAD)
#
# A decoder's files are those the compiler reads to build it - its source
# in cli/, the files of core/ it is made of and their headers - asked of
# the compiler itself (-MM), with the commands of the Makefile. A change in
# one of them without a new version is a warning (in the CI: an
# annotation on the run), never an error.
set -euo pipefail

tag=${1:-$(git describe --tags --abbrev=0 --match 'v[0-9]*' HEAD 2>/dev/null || true)}
[ -n "$tag" ] || { echo "check-versions: no Release tag (vX.Y.Z) to compare with"; exit 0; }

# the version of a decoder in cli/versions.h of a commit; before that file
# existed, the decoders showed the version of TWIST Console
version_at() {   # version_at <commit> <TWISTD|OPERAD|PI4D>
    local v
    v=$(git show "$1:cli/versions.h" 2>/dev/null | sed -n "s/^#define $2_VERSION *\"\([^\"]*\)\".*/\1/p")
    [ -n "$v" ] || v=$(git show "$1:core/twdefs.h" | sed -n 's/^#define TW_VERSION *"\([^"]*\)".*/\1/p')
    echo "$v"
}

# the files the compiler reads to build a decoder
files_of() {     # files_of <program>
    make -Bn "$1" 2>/dev/null | grep -E ' -c [^ ]+\.c ' | while read -r cmd; do
        cmd=$(sed -E 's/ -MMD| -MP//g; s/ -c ([^ ]+) -o [^ ]+/ -MM \1/' <<<"$cmd")
        eval "$cmd"
    done | sed 's/^[^:]*://; s/\\$//' | tr ' ' '\n' | grep -v '^$' | sed 's#^\./##' |
        grep -v '^cli/versions.h$' | sort -u
}

status=0
echo "Decoders since $tag:"
for prog in twistd operad pi4d cwd; do
    key=$(tr a-z A-Z <<<"$prog"); key=${key%D}D            # twistd -> TWISTD
    [ "$prog" = pi4d ] && key=PI4D
    # a decoder that came after that Release: new, nothing to compare
    src=cli/$prog.c; [ "$prog" = operad ] && src=cli/twistd.c
    if ! git cat-file -e "$tag:$src" 2>/dev/null; then
        echo "  $prog $(sed -n "s/^#define ${key}_VERSION *\"\([^\"]*\)\".*/\1/p" cli/versions.h): new since $tag"
        continue
    fi
    old=$(version_at "$tag" "$key"); new=$(version_at HEAD "$key")
    # the working tree, if cli/versions.h is changed but not committed
    cur=$(sed -n "s/^#define ${key}_VERSION *\"\([^\"]*\)\".*/\1/p" cli/versions.h)
    [ -n "$cur" ] && new=$cur
    changed=$(git diff --name-only "$tag" -- $(files_of "$prog") | tr '\n' ' ')
    if [ -z "$changed" ]; then
        echo "  $prog $new: unchanged"
    elif [ "$old" != "$new" ]; then
        echo "  $prog $old -> $new: changed ($changed)"
    else
        echo "  $prog $new: CHANGED without a new version: $changed"
        [ -n "${GITHUB_ACTIONS:-}" ] && echo "::warning title=$prog version::$prog changed since $tag ($changed) but its version is still $new (cli/versions.h)"
        status=1
    fi
done
[ $status = 0 ] || echo "  -> raise its version in cli/versions.h, and say why in CHANGELOG.md (Decoders)"
exit 0

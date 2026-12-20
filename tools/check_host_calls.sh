#!/usr/bin/env bash
# base's calls on the host go through mcpplibs.os (mcpp design 2026-12-21 D4).
#
# An ok image's C library answers some POSIX calls differently from a native build's: it keeps no
# mode on a copy and refuses most mode changes, and base runs inside one (xlings' and mcpp's). A call
# whose answer differs is made through the primitive with one definition in both forms.
# host-calls.tsv states the calls and their primitives, host-calls-allowed.tsv the direct calls
# admitted and why; a call that matches the first and not the second is an error.
set -u
cd "$(dirname "$0")/.."
here=tools

rows() { grep -v '^#' "$1" | grep -v '^[[:space:]]*$'; }

failed=0
while IFS=$'\t' read -r pattern replacement reason; do
    found=$(grep -rnE "$pattern" libs platform subos services hostdoor --include='*.cpp' --include='*.cppm' 2>/dev/null \
            | grep -v '/tests/')
    while IFS=$'\t' read -r file allowed _; do
        [ "$allowed" = "$pattern" ] || continue
        found=$(printf '%s\n' "$found" | grep -v "^$file:")
    done < <(rows "$here/host-calls-allowed.tsv")
    found=$(printf '%s\n' "$found" | grep -v '^$')
    if [ -n "$found" ]; then
        echo "host calls: made directly, where $replacement is the primitive:"
        echo "$found"
        echo "  why: $reason"
        failed=1
    fi
done < <(rows "$here/host-calls.tsv")

while IFS=$'\t' read -r file pattern _; do
    if ! grep -qE "$pattern" "$file" 2>/dev/null; then
        echo "host calls: host-calls-allowed.tsv admits '$pattern' in $file, which makes no such call"
        failed=1
    fi
done < <(rows "$here/host-calls-allowed.tsv")

[ "$failed" = 0 ] && echo "host calls: made through their primitives"
exit "$failed"

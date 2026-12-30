#!/bin/bash
# The tile renderer's bench in parts that run side by side (make sim-render):
#
#   scripts/render_parts.sh BENCH DIR JOBS < LINES
#
# A line is a list of scenes and then the bench's options. It is cut into parts of 5 scenes, each a run of the bench with its scenes one after
# the other: what one leaves behind (the texture cache, the registers) is the next one's to cope with. The logs are DIR/partN.log, and are
# printed in the lines' order when all are done.
set -o pipefail
bench=$1 dir=$2 jobs=$3
rm -f "$dir"/part[0-9]*.log
awk '{
    options = ""; count = 0
    for (i = 1; i <= NF; i++) if (options != "" || $i ~ /^-/) options = options " " $i; else scene[++count] = $i
    for (i = 1; i <= count; i += 5) {
        part = ""
        for (k = i; k < i + 5 && k <= count; k++) part = part " " scene[k]
        printf "%02d%s%s\n", ++n, part, options
    }
}' > "$dir/parts"
sed "s,^[0-9]*,& $bench," "$dir/parts" | xargs -P "$jobs" -L 1 bash -c 'n=$1; shift; "$@" > "$0/part$n.log" 2>&1' "$dir"
total=$(wc -l < "$dir/parts")
[ -s "$dir/parts" ] || { echo "sim-render: no scenes"; exit 1; }
while read -r n _; do cat "$dir/part$n.log"; done < "$dir/parts"
passed=$(grep -l '^tb_render: PASS' "$dir"/part[0-9]*.log | wc -l)
echo "sim-render: $passed of $total parts pass"
[ "$passed" = "$total" ]

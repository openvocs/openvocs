#!/bin/bash
#
# usage: MEMMON_REMOTE=user@host pull.sh [process name]
#
# Fetches the log of memmon.sh of the process (default ov_cc_vocs) from
# MEMMON_REMOTE and plots it to <name>.jpg (gnuplot), the values to <name>.log.
#
#   MEMMON_REMOTE       ssh destination of the host memmon.sh runs on (required)
#   MEMMON_REMOTE_DIR   its MEMMON_DIR there (default
#                       .local/state/openvocs-memmon, within the home there)

set -eu

process="${1:-ov_cc_vocs}"

case "$process" in
    -h | --help)
        sed -n '3,10p' "$0" | sed 's/^# \{0,1\}//'
        exit 0
        ;;
    */* | .*)
        echo "invalid process name: $process" >&2
        exit 1
        ;;
esac

if [ -z "${MEMMON_REMOTE:-}" ]; then
    sed -n '3,10p' "$0" | sed 's/^# \{0,1\}//' >&2
    exit 1
fi

remote_dir="${MEMMON_REMOTE_DIR:-.local/state/openvocs-memmon}"

scp -p -- "$MEMMON_REMOTE:$remote_dir/memmon_$process.log" .
sed -e 's/^\([^ ]*\) \([^ ]*\).* \(.*\)$/\1 \2 \3/' "memmon_$process.log" > memmon.log
gnuplot -e "set t jpeg giant size 2000,2000; set o 'memmon.jpg'; plot 'memmon.log' u 0:3 w l"
mv memmon.log "$process.log"
mv memmon.jpg "$process.jpg"

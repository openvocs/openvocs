#!/bin/bash
#
# usage: memmon.sh [process name]
#
# Appends a line "date time pid rss_kB [pid rss_kB ...]" of each process of
# the name (default ov_cc_vocs) to memmon_<name>.log in MEMMON_DIR, a
# directory of the user only (default ~/.local/state/openvocs-memmon), e.g. once
# a minute by cron. pull.sh fetches it.

set -u

PROCESS_NAME="${1:-ov_cc_vocs}"

case "$PROCESS_NAME" in
    -h | --help)
        sed -n '3,8p' "$0" | sed 's/^# \{0,1\}//'
        exit 0
        ;;
    */* | .*)
        echo "invalid process name: $PROCESS_NAME" >&2
        exit 1
        ;;
esac

# not a predictable name in /tmp: anybody could create it first, or a link
MEMMON_DIR="${MEMMON_DIR:-${XDG_STATE_HOME:-$HOME/.local/state}/openvocs-memmon}"

(umask 077 && mkdir -p -- "$MEMMON_DIR") || exit 1
if [ -L "$MEMMON_DIR" ] || [ ! -O "$MEMMON_DIR" ]; then
    echo "$MEMMON_DIR is a link or not ours" >&2
    exit 1
fi

LOG_FILE="$MEMMON_DIR/memmon_$PROCESS_NAME.log"

REPORT="$(date "+%Y-%m-%d %H:%M:%S")"

for PID in $(pgrep -- "$PROCESS_NAME"); do
    MEMORY_USAGE=$(awk '/^VmRSS/ {print $2}' "/proc/$PID/status" 2> /dev/null)
    if [ -n "$MEMORY_USAGE" ]; then
        REPORT="$REPORT $PID ${MEMORY_USAGE}"
    fi
done

echo "$REPORT"
echo "$REPORT" >> "$LOG_FILE"

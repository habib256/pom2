#!/bin/sh
# headless_hangup.sh <pom2_headless> <rom> <disk>: SIGHUP ends the program as SIGTERM
# does (HangupSignal.h).
#   1. a hangup: "shutting down.", exit 0 (its default action: exit 129);
#   2. a hangup with nobody left to read the log: still exit 0 (SIGPIPE: 141);
#   3. started with SIGHUP ignored, as nohup does: a hangup changes nothing.
set -u
tool=$1
rom=$2
work=$(mktemp -d) || exit 1
pid=
trap '[ -z "$pid" ] || kill -9 "$pid" 2>/dev/null; rm -rf "$work"' EXIT

fail() { echo "FAIL: $1"; cat "$work/log" 2>/dev/null; exit 1; }

# The disk is a copy: the program may write to it.
cp "$3" "$work/disk.dsk" && chmod u+w "$work/disk.dsk" || fail "cannot copy $3"
set -- --rom "$rom" --disk "$work/disk.dsk" --no-setup --port $((20000 + $$ % 20000))

# The program prints this line once its handlers are in place.
wait_ready() {
    n=0
    until grep -q 'running\. telnet' "$work/log" 2>/dev/null; do
        kill -0 "$pid" 2>/dev/null || fail "the program ended by itself"
        n=$((n + 1)); [ $n -lt 300 ] || fail "the program never came up"
        sleep 0.1
    done
}
ended_well() {
    wait "$pid"; code=$?; pid=
    [ $code -eq 0 ] || fail "$1: exit $code, expected 0"
}

"$tool" "$@" >"$work/log" 2>&1 & pid=$!
wait_ready
kill -HUP "$pid"
ended_well "a hangup"
grep -q 'shutting down' "$work/log" || fail "a hangup did not go through the normal end"

# The log goes to a pipe whose reader leaves after the ready line.
rm -f "$work/log"; mkfifo "$work/pipe"
"$tool" "$@" >"$work/pipe" 2>&1 & pid=$!
while IFS= read -r line; do
    printf '%s\n' "$line" >>"$work/log"
    case $line in *'running. telnet'*) break ;; esac
done <"$work/pipe"
wait_ready
kill -HUP "$pid"
ended_well "a hangup with the log's reader gone"

rm -f "$work/log"
(trap '' HUP; exec "$tool" "$@") >"$work/log" 2>&1 & pid=$!
wait_ready
kill -HUP "$pid"
sleep 1
kill -0 "$pid" 2>/dev/null || fail "an ignored hangup (nohup) ended the program"
kill -TERM "$pid"
ended_well "SIGTERM"
echo "headless_hangup: OK"

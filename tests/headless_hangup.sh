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
set -- --rom "$rom" --disk "$work/disk.dsk" --no-setup
# Below 32768, where Linux starts handing out ephemeral ports.
port=$((20000 + $$ % 10000))

# bring_up <starter> [arguments]: run the starter, which sets pid, until the
# program prints its ready line (its handlers are in place by then). A port that
# another process holds ends the program: the next port then.
bring_up() {
    tries=0
    while :; do
        "$@"
        n=0
        until grep -q 'running\. telnet' "$work/log" 2>/dev/null; do
            if grep -q 'SSC listener failed' "$work/log" 2>/dev/null; then
                wait "$pid"; pid=
                tries=$((tries + 1)); [ $tries -lt 20 ] || fail "no free port"
                port=$((port + 1))
                continue 2
            fi
            kill -0 "$pid" 2>/dev/null || fail "the program ended by itself"
            n=$((n + 1)); [ $n -lt 300 ] || fail "the program never came up"
            sleep 0.1
        done
        return 0
    done
}
start_plain() { "$tool" "$@" --port "$port" >"$work/log" 2>&1 & pid=$!; }
# The log goes to a pipe whose reader leaves after the ready line.
start_piped() {
    rm -f "$work/log"
    "$tool" "$@" --port "$port" >"$work/pipe" 2>&1 & pid=$!
    while IFS= read -r line; do
        printf '%s\n' "$line" >>"$work/log"
        case $line in *'running. telnet'*) break ;; esac
    done <"$work/pipe"
}
start_nohup() { (trap '' HUP; exec "$tool" "$@" --port "$port") >"$work/log" 2>&1 & pid=$!; }
ended_well() {
    wait "$pid"; code=$?; pid=
    [ $code -eq 0 ] || fail "$1: exit $code, expected 0"
}

bring_up start_plain "$@"
kill -HUP "$pid"
ended_well "a hangup"
grep -q 'shutting down' "$work/log" || fail "a hangup did not go through the normal end"

mkfifo "$work/pipe"
bring_up start_piped "$@"
kill -HUP "$pid"
ended_well "a hangup with the log's reader gone"

rm -f "$work/log"
bring_up start_nohup "$@"
kill -HUP "$pid"
sleep 1
kill -0 "$pid" 2>/dev/null || fail "an ignored hangup (nohup) ended the program"
kill -TERM "$pid"
ended_well "SIGTERM"
echo "headless_hangup: OK"

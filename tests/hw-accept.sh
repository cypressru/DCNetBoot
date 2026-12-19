#!/usr/bin/env bash
# Hardware acceptance over dcload-ip: the loader must reject a manifest whose
# key does not chain to root, reject a payload with a flipped bit, and boot a
# good one.
#
#   DC_IP=<console address> tests/hw-accept.sh
#
# The success case runs last: handing off to the payload desyncs dcload and
# needs a power cycle; the rejection cases don't.
set -uo pipefail

cd "$(dirname "$0")/.."
DC_IP="${DC_IP:?set DC_IP to the console address}"
PORT=9080
SCRATCH="$(mktemp -d "${TMPDIR:-/tmp}/pop-hw.XXXXXX")"
SRVLOG="$SCRATCH/serve.log"
trap 'pkill -f "tools/pop-serve" >/dev/null 2>&1; rm -rf "$SCRATCH"' EXIT
PASS=0; FAIL=0

wait_for_dc() { # <tries>
    local tries="${1:-12}"
    echo "  ...waiting for $DC_IP (power-cycle into dcload if wedged)"
    for _ in $(seq 1 "$tries"); do
        # Not ping: a wedged dcload answers ICMP but refuses uploads.
        if timeout 20 kos-tool -t "$DC_IP" -l -x tests/ping.elf >/dev/null 2>&1; then
            return 0
        fi
        sleep 5
    done
    echo "  gave up waiting"; return 1
}

# A stale server on the port would turn a rejection test into a pass, so
# confirm this instance and its key variant are the ones answering.
start_server() { # extra args...
    pkill -f "tools/pop-serve" >/dev/null 2>&1
    for _ in $(seq 1 20); do
        ss -lnt 2>/dev/null | grep -q ":$PORT " || break
        sleep 0.5
    done

    if ss -lnt 2>/dev/null | grep -q ":$PORT "; then
        echo "  ERROR  port $PORT still held; refusing to run against it"
        return 1
    fi

    nohup ./tools/pop-serve --port "$PORT" --payload payloads/hello/payload.bin "$@" > "$SRVLOG" 2>&1 &

    for _ in $(seq 1 20); do
        curl -s --max-time 2 "http://127.0.0.1:$PORT/manifest" >/dev/null 2>&1 && break
        sleep 0.5
    done

    local served expected
    served=$(curl -s --max-time 3 "http://127.0.0.1:$PORT/manifest" | head -1 | cut -d' ' -f2)
    expected=$(python3 -c "print(open('keys/release.pub','rb').read().hex())")

    if [[ " $* " == *" --wrong-key "* ]]; then
        [[ "$served" != "$expected" ]] || { echo "  ERROR  --wrong-key server is serving the real release key"; return 1; }
    else
        [[ "$served" == "$expected" ]] || { echo "  ERROR  server is not using the real release key"; return 1; }
    fi
    return 0
}

run_case() { # <name> <expect-regex> <server args...>
    local name="$1" expect="$2"; shift 2

    if ! start_server "$@"; then
        echo "  FAIL  $name (server setup failed -- result would be meaningless)"
        FAIL=$((FAIL+1))
        return
    fi

    wait_for_dc 12 || { echo "  FAIL  $name (Dreamcast unreachable)"; FAIL=$((FAIL+1)); return; }

    local log="$SCRATCH/run.log"
    timeout 150 kos-tool -t "$DC_IP" -l -x loader/loader.elf > "$log" 2>&1

    if grep -aqE "$expect" "$log"; then
        echo "  PASS  $name"; PASS=$((PASS+1))
    else
        echo "  FAIL  $name (expected /$expect/)"
        grep -aE "loader\]|payload\]" "$log" | tail -6 | sed 's/^/        /'
        FAIL=$((FAIL+1))
    fi
}


# Long initial wait; may need a manual power cycle.
if ! wait_for_dc 120; then
    echo "Dreamcast never appeared at $DC_IP -- power-cycle it into dcload and rerun."
    exit 1
fi

echo "== hardware acceptance =="
run_case "reject manifest not chaining to root" "MANIFEST REJECTED" --wrong-key
run_case "reject payload failing its hash"      "PAYLOAD REJECTED"  --corrupt-payload
run_case "boot a verified network payload"      "payload verified"

echo
echo "== $PASS passed, $FAIL failed =="
echo "server reports:"; grep -a "REPORT" "$SRVLOG" | sed 's/^/  /'
[[ $FAIL -eq 0 ]]

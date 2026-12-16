#!/bin/bash
# Two-process multiplayer smoke test on one machine: a Savanna host and a
# client that joins it over localhost (scripted by NetTest, Multiplayer.hpp).
#   tools/nettest.sh <bin dir with savanna> <output dir>
# Headless (VE_HEADLESS=1) and under xvfb-run if it is installed.
# Exit 0 when both processes finish their scripts with no "NO" / TIMEOUT.
# NETTEST_SIM="latency=80,jitter=20,loss=0.05": both run over a bad network (VE_NET_SIM).
# NETTEST_SERVER=1: the host runs in dedicated server mode (VE_SERVER), on the
# built-in null GPU (checked: the host log must say "Engine: null GPU").
# NETTEST_RENDEZVOUS=1: a ve_rendezvous server runs too; the host advertises a
#   session code and the client joins by code. NETTEST_NAT=restricted|blocked
#   puts both behind a simulated NAT (blocked: the client must use the relay;
#   checked from the client log).
# VE_NULL_GPU=1 (passed through): both processes on the null GPU, much faster
#   with software rendering (the screenshots are then blank).
set -u
BIN=${1:?bin dir}; OUT=${2:?output dir}
mkdir -p "$OUT" && OUT=$(cd "$OUT" && pwd) # (absolute: we cd into the bin dir)
PORT=${NETTEST_PORT:-17777}
X=(); command -v xvfb-run >/dev/null && X=(xvfb-run -a -s "-screen 0 1280x720x24")
cd "$BIN"
SIM=${NETTEST_SIM:-}
CLIENT_NET=join:127.0.0.1:$PORT
RZ=
if [ "${NETTEST_RENDEZVOUS:-0}" = 1 ]; then
    RZPORT=$((PORT + 1))
    ./ve_rendezvous --port $RZPORT --for 1300 > "$OUT/rendezvous.log" 2>&1 &
    RZ=$!
    export VE_RENDEZVOUS=127.0.0.1:$RZPORT VE_SESSION_CODE=NETTEST
    CLIENT_NET=code:NETTEST
    [ -n "${NETTEST_NAT:-}" ] && SIM="${SIM:+$SIM,}nat=$NETTEST_NAT"
fi
VE_NET_SIM=$SIM VE_SERVER=${NETTEST_SERVER:-0} VE_HEADLESS=1 SAVANNA_NET=host:$PORT SAVANNA_NAME=Hosting SAVANNA_NETTEST=host SAVANNA_SHOTS="$OUT" VE_SAVE_DIR="$OUT/host-saves" \
    timeout 1200 "${X[@]}" ./savanna > "$OUT/host.log" 2>&1 &
HOST=$!
sleep "${NETTEST_DELAY:-8}" # the host is up (it queues a client that's early anyway)
VE_NET_SIM=$SIM VE_HEADLESS=1 SAVANNA_NET=$CLIENT_NET SAVANNA_NAME=Visitor SAVANNA_NETTEST=client SAVANNA_SHOTS="$OUT" VE_SAVE_DIR="$OUT/client-saves" \
    timeout 1200 "${X[@]}" ./savanna > "$OUT/client.log" 2>&1
CLIENT=$?
wait $HOST; HOSTEXIT=$?
grep -h "\[nettest" "$OUT/host.log" "$OUT/client.log"
echo "host exit=$HOSTEXIT client exit=$CLIENT vulkan=$(cat "$OUT"/*.log | grep -c '\[vulkan\]')"
[ -n "$RZ" ] && kill $RZ 2>/dev/null
FAIL=0
if [ "${NETTEST_SERVER:-0}" = 1 ]; then
    if grep -q "Engine: null GPU" "$OUT/host.log"; then echo "[nettest host] server on the null GPU: yes"; else echo "[nettest host] server on the null GPU: NO"; FAIL=1; fi
fi
if [ -n "$RZ" ]; then
    if grep -q "connected to the host" "$OUT/client.log"; then
        ROUTE=$(grep -o "connected to the host .*" "$OUT/client.log" | head -1)
        echo "[nettest client] joined by session code: yes ($ROUTE)"
        if [ "${NETTEST_NAT:-}" = blocked ] && ! grep -q "through the relay" "$OUT/client.log"; then echo "[nettest client] blocked NAT used the relay: NO"; FAIL=1; fi
    else
        echo "[nettest client] joined by session code: NO"; FAIL=1
    fi
fi
if [ $FAIL -ne 0 ] || [ $HOSTEXIT -ne 0 ] || [ $CLIENT -ne 0 ] || grep -hE "\[nettest.*(NO\b|TIMEOUT|FAILED)" "$OUT/host.log" "$OUT/client.log" >/dev/null; then exit 1; fi

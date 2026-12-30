#!/bin/bash
# Two Bambu cloud accounts in one process: ./test.sh login, then ./test.sh run [minutes].
# ./test.sh signed: which step of adding account B breaks A's camera and signed commands; then both accounts in two
# processes. It sends status queries and camera address requests to both printers, nothing that moves or prints.
# Account A is the one signed in in LynxSlicer; account B gets a data folder of its own. "run" only listens.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
app="$HOME/.local/opt/LynxSlicer"
a="$HOME/.config/LynxSlicer"
b="$HOME/.config/LynxSlicer-B"
lib=libbambu_networking_02.08.04.so

if pgrep -f "^$app/bin/orca-slicer" >/dev/null; then echo "Close LynxSlicer first." >&2; exit 1; fi
[ -f "$a/plugins/$lib" ] || { echo "No $lib in $a/plugins; the plug-in's version changed." >&2; exit 1; }

case "${1:-}" in
login)
    mkdir -p "$b"
    cp -rn "$a/plugins" "$b/"
    # The sign-in page's data (cookies) is kept per user, not per data folder: apart, or B may come up as A.
    mkdir -p "$b/webdata" "$b/webcache"
    # A new folder has Bambu's plug-in and its sign-in off; take both settings from account A's folder.
    python3 - "$a/LynxSlicer.conf" "$b/LynxSlicer.conf" <<'PY'
import json, os, sys
def load(path):  # JSON, then a checksum line
    return json.loads(open(path).read().split("\n# ")[0]) if os.path.exists(path) else {}
a, b = load(sys.argv[1]), load(sys.argv[2])
for key in ("installed_networking", "network_plugin_version", "cloud_providers", "region"):
    if key in a.get("app", {}):
        b.setdefault("app", {})[key] = a["app"][key]
with open(sys.argv[2], "w") as f:
    json.dump(b, f, indent=4)
PY
    echo "Sign in to Bambu account B on the Home page (unfold "Bambu Cloud", not Orca Cloud), check that its printer shows up on the Device tab, then close the app."
    XDG_DATA_HOME="$b/webdata" XDG_CACHE_HOME="$b/webcache" "$app/orca-slicer" --datadir "$b" >/dev/null 2>&1 || true
    ;;
smoke|run|signed)
    [ -x "$here/bambu_two_sessions" ] || "$here/build.sh"
    t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
    mkdir "$t/1" "$t/2"
    # Two file copies: one loaded library holds only one agent.
    cp "$a/plugins/$lib" "$t/1/"; cp "$a/plugins/$lib" "$t/2/"
    args=(--plugin "$t/1/$lib" --plugin-b "$t/2/$lib" --scratch "$t")
    if [ "$1" = run ]; then
        [ -f "$b/BambuNetworkEngine.conf" ] || { echo "Account B is not set up; run ./test.sh login first." >&2; exit 1; }
        args+=(--config-a "$a" --config-b "$b" --minutes "${2:-10}")
    fi
    # The plug-in looks for Debian's certificate bundle; the app points it to the system's own, as here for Fedora.
    for c in /etc/ssl/certs/ca-certificates.crt /etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem; do
        [ -f "$c" ] && { export SSL_CERT_FILE="$c"; break; }
    done
    if [ "$1" = signed ]; then
        # Each folder's own install id, as the app sends it.
        id() { python3 -c 'import json,sys; print(json.loads(open(sys.argv[1]).read().split("\n# ")[0])["app"].get("slicer_uuid",""))' "$1/LynxSlicer.conf"; }
        ida=$(id "$a"); idb=$(id "$b")
        "$here/bambu_two_sessions" signed "${args[@]}" --config-a "$a" --config-b "$b" --device-id-a "$ida" --device-id-b "$idb" | grep -E "CHECK|FATAL|no |failed" || true
        for mode in steps together; do
            echo "-- $mode"
            "$here/bambu_two_sessions" $mode "${args[@]}" --config-a "$a" --config-b "$b" --device-id-a "$ida" --device-id-b "$idb" | grep -E "CAMERA|FATAL|no " || true
        done
        echo "-- two processes"
        "$here/bambu_two_sessions" solo --plugin "$t/1/$lib" --scratch "$t" --config-a "$a" --device-id-a "$ida" --checks 4 | grep -E "CHECK|FATAL|no " | sed "s/^/main account: /" &
        sleep 18
        "$here/bambu_two_sessions" solo --plugin "$t/2/$lib" --scratch "$t" --config-a "$b" --device-id-a "$idb" --checks 2 | grep -E "CHECK|FATAL|no " | sed "s/^/account B:    /" || true
        wait
        exit 0
    fi
    "$here/bambu_two_sessions" "$1" "${args[@]}"
    ;;
*) echo "usage: $0 login | smoke | run [minutes] | signed" >&2; exit 2 ;;
esac

"""Record raw PrusaLink polls as JSON lines, to turn into test fixtures later.

  PRUSALINK_PASSWORD=... python3 lynx/core/tools/prusalink_record.py --host IP --out file.jsonl
  PRUSALINK_API_KEY=...  python3 lynx/core/tools/prusalink_record.py --host IP --out file.jsonl

The password or API key comes from the environment or a prompt, never argv. Lines {"t", "error"} come
first while the printer does not answer; the first successful line is GET /api/version without its
hostname (for the firmware version); then one line per poll: {"t", "status",
"job"} (job null on 204), or {"t", "error"} when the printer did not answer. /api/v1/info (serial,
hostname) is not recorded. The job replies hold file names, so look at the file before sharing it.
Read-only: GETs only. Ctrl+C to stop.
"""
import argparse
import getpass
import json
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from lynx_core import prusalink  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--user", default=prusalink.DEFAULT_USER)
    ap.add_argument("--interval", type=float, default=2.0)
    args = ap.parse_args()
    key = os.environ.get("PRUSALINK_API_KEY")
    creds = {"api_key": key} if key else {
        "user": args.user, "password": os.environ.get("PRUSALINK_PASSWORD") or getpass.getpass("PrusaLink password: ")}
    poller = prusalink.Poller(args.host, creds)

    def write(rec):
        with open(args.out, "a") as f:
            f.write(json.dumps({"t": time.time(), **rec}) + "\n")

    version = None
    while True:
        try:
            if version is None:  # retried until the printer answers once
                reply = poller.get("/api/version")
                if not isinstance(reply, dict):
                    raise OSError("/api/version sent no version object")
                version = {k: v for k, v in reply.items() if k != "hostname"}
                write({"version": version})
            # Both endpoints every time (unlike Poller.poll) so the recording shows /api/v1/job in every state.
            write({"status": poller.get("/api/v1/status"), "job": poller.get("/api/v1/job")})
        except (prusalink.AuthError, prusalink.Unsupported):
            raise
        except (OSError, ValueError) as e:
            write({"error": str(e)})
        time.sleep(args.interval)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass

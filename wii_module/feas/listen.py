"""Ask the feasibility module on the Wii for its report and keep the latest copy.

usage: python listen.py [wii-ip]
Asks every 5 s (broadcast, plus the Wii's address if given or once found), prints the report
whenever it changes, and saves every new copy to feas_report.txt next to this script.
Stop with Ctrl+C.
"""
import socket
import sys
import time
from pathlib import Path

PORT = 47830
OUT = Path(__file__).with_name("feas_report.txt")


def targets(extra: set[str]) -> set[str]:
    t = {"255.255.255.255", *extra}
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if not ip.startswith("127."):
                t.add(".".join(ip.split(".")[:3] + ["255"]))
    except OSError:
        pass
    return t


def main() -> int:
    known = set(sys.argv[1:])
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.bind(("", 0))
    last = ""
    print("Asking the Wii for its feasibility report every 5 s (Ctrl+C to stop)...")
    while True:
        for t in targets(known):
            try:
                s.sendto(b"RAFEAS?", (t, PORT))
            except OSError:
                pass
        parts: list[bytes] = []
        end = time.monotonic() + 5
        while (left := end - time.monotonic()) > 0:
            s.settimeout(left)
            try:
                data, (src, _) = s.recvfrom(4096)
            except (socket.timeout, OSError):
                break
            if data.startswith(b"RAFEAS1"):
                parts = [data]
                known.add(src)
            elif parts:
                parts.append(data)
        if not parts:
            continue
        text = b"".join(parts).decode("ascii", "replace")
        if text != last:
            last = text
            stamp = time.strftime("%H:%M:%S")
            print(f"\n===== {stamp} =====\n{text}", flush=True)
            with OUT.open("a", encoding="utf-8") as f:
                f.write(f"===== {stamp} =====\n{text}\n")


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        pass

"""Ask the Wii-only module for its report every 5 s and keep each new copy.

usage: python listen_wo.py [wii-ip]
Prints the report whenever it changes and appends it to wo_report.txt here.
"""
import socket, sys, time
from pathlib import Path

PORT = 47830
OUT = Path(__file__).with_name("wo_report.txt")


def main() -> int:
    # the general broadcast address can leave by the wrong adapter (WSL, VPNs):
    # also ask each local 192.168/10/172 network's own broadcast address (/24)
    targets = {"255.255.255.255", *sys.argv[1:]}
    try:
        for ip in socket.gethostbyname_ex(socket.gethostname())[2]:
            if ip.startswith(("192.168.", "10.", "172.")):
                targets.add(ip.rsplit(".", 1)[0] + ".255")
    except OSError:
        pass
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.bind(("", 0))
    last = ""
    print("Asking the Wii for its report every 5 s (Ctrl+C to stop)...", flush=True)
    while True:
        for t in targets:
            try:
                s.sendto(b"RAWO?", (t, PORT))
            except OSError:
                pass
        parts, end = [], time.monotonic() + 5
        while (left := end - time.monotonic()) > 0:
            s.settimeout(left)
            try:
                data, (src, _) = s.recvfrom(4096)
            except (socket.timeout, OSError):
                break
            if data.startswith(b"RAWO1"):
                parts = [data]
                if src not in targets:
                    print(f"(Wii answered from {src})", flush=True)
                targets.add(src)
            elif parts:
                parts.append(data)
        if parts:
            text = b"".join(parts).decode("ascii", "replace")
            if text != last:
                last = text
                block = f"===== {time.strftime('%H:%M:%S')} =====\n{text}"
                print(block, flush=True)
                with OUT.open("a", encoding="utf-8") as f:
                    f.write(block + "\n")


if __name__ == "__main__":
    sys.exit(main())

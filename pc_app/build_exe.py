"""Builds RA-WiiFi.exe:  python build_exe.py OUT_FOLDER   (needs: pip install pyinstaller pillow;
wiira_rc.dll built first, see native/)."""
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

HERE = Path(__file__).resolve().parent


def main() -> int:
    out = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as t:
        im = Image.open(HERE / "icon.png").convert("RGBA")
        im.save(Path(t) / "icon.ico", sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 240)])
        cmd = [sys.executable, "-m", "PyInstaller", "--noconfirm", "--onefile", "--windowed", "--noupx", "--name", "RA-WiiFi",
               "--icon", str(Path(t) / "icon.ico"), "--distpath", str(out), "--workpath", t, "--specpath", t,
               "--paths", str(HERE), "--paths", str(HERE.parent / "wii_hasher"),
               "--hidden-import", "wii_hash", "--hidden-import", "gui",
               "--exclude-module", "numpy",
               "--add-binary", f"{HERE / 'wiira_rc.dll'}:.", "--add-data", f"{HERE / 'icon.png'}:.",
               "--add-data", f"{HERE / 'fonts'}:fonts", str(HERE / "app.py")]
        return subprocess.run(cmd).returncode


if __name__ == "__main__":
    sys.exit(main())

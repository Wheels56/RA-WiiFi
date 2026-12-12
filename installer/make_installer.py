"""Build the SD-card files that install the RA-WiiFi cIOS with the d2x cIOS Installer.

Adds one cIOS group, "d2x-v11-beta3-ra": base IOS56 with the normal d2x-v11-beta3 modules plus
RAWIFI.app (the RetroAchievements module with the Wi-Fi link). Every group already in the
ciosmaps.xml you give it (the stock one, or one already extended) is kept byte for byte.

usage: python make_installer.py <ciosmaps.xml to extend> <folder with the d2x-v11-beta3 .app files>
Output: ../release/sd_card/apps/d2x-cios-installer/  (ciosmaps.xml + d2x-v11-beta3-ra/)

"""
import re
import shutil
import sys
from pathlib import Path

GROUP = "d2x-v11-beta3-ra"
MODULE = "RAWIFI"
BASE = "56"
ROOT = Path(__file__).resolve().parent.parent
CR, LF = chr(13), chr(10)


def stock_base(xml: str) -> re.Match:
    grp = re.search(r'<ciosgroup name="d2x-v11-beta3" .*?</ciosgroup>', xml, re.S)
    if not grp:
        raise ValueError("no d2x-v11-beta3 group in ciosmaps.xml")
    m = re.search(r'(<base ios="%s" version="\d+" contentscount=")(\d+)(" modulescount=")(\d+)(">)(.*?)(</base>)'
                  % BASE, grp.group(0), re.S)
    if not m:
        raise ValueError("base 56 not found in the d2x-v11-beta3 group")
    return m


def make_ciosmaps(xml: str) -> str:
    if f'<ciosgroup name="{GROUP}"' in xml:
        xml = re.sub(r'\t<ciosgroup name="%s".*?</ciosgroup>\n' % GROUP, "", xml, flags=re.S)
        count = int(re.search(r'ciosgroupscount="(\d+)"', xml).group(1))
        xml = xml.replace(f'ciosgroupscount="{count}"', f'ciosgroupscount="{count - 1}"', 1)
    m = stock_base(xml)
    body = m.group(6)
    ids = [int(x, 16) for x in re.findall(r'<content id="(0x[0-9a-fA-F]+)"', body)]
    indent = re.search(LF + r"(\t+)<content", body).group(1)
    body = (body.rstrip() + LF + indent
            + f'<content id="{max(ids) + 1:#x}" module="{MODULE}" tmdmoduleid="-1"/>' + LF + "\t\t")
    base_block = f"{m.group(1)}{int(m.group(2)) + 1}{m.group(3)}{int(m.group(4)) + 1}{m.group(5)}{body}{m.group(7)}"
    version = re.search(r'<ciosgroup name="d2x-v11-beta3" version="(\d+)"', xml).group(1)
    group = (f'\t<ciosgroup name="{GROUP}" version="{version}" basescount="1">' + LF
             + "\t\t<!-- RA-WiiFi: d2x-v11-beta3 base 56 + RetroAchievements over Wi-Fi module -->" + LF
             + "\t\t" + base_block + LF + "\t</ciosgroup>" + LF)
    count = int(re.search(r'ciosgroupscount="(\d+)"', xml).group(1))
    xml = xml.replace(f'ciosgroupscount="{count}"', f'ciosgroupscount="{count + 1}"', 1)
    return xml.replace("</ciosmaps>", group + "</ciosmaps>", 1)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    src_xml, mods_in = Path(sys.argv[1]), Path(sys.argv[2])
    raw = src_xml.read_bytes().decode("utf-8")
    crlf = (CR + LF) in raw
    xml = raw.replace(CR + LF, LF)
    dst = ROOT / "release" / "sd_card" / "apps" / "d2x-cios-installer"
    mods = dst / GROUP
    mods.mkdir(parents=True, exist_ok=True)
    new_xml = make_ciosmaps(xml)
    if crlf:
        new_xml = new_xml.replace(LF, CR + LF)
    (dst / "ciosmaps.xml").write_bytes(new_xml.encode("utf-8"))
    needed = re.findall(r'module="(\w+)"', stock_base(xml).group(0))
    for name in needed:
        shutil.copy2(mods_in / f"{name}.app", mods / f"{name}.app")
    shutil.copy2(ROOT / "release" / f"{MODULE}.app", mods / f"{MODULE}.app")
    print(f"wrote {dst}: ciosmaps.xml + {GROUP}/ ({', '.join(needed + [MODULE])})")
    return 0


if __name__ == "__main__":
    sys.exit(main())

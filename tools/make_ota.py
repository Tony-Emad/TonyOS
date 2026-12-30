#!/usr/bin/env python3
"""Publish an over-the-air update: copies the board build into ota/.

    make ota-release NOTES="What changed"      (builds first)
    python3 tools/make_ota.py --notes "What changed"

Writes ota/tonyos.bin.gz and ota/ota.json. Commit and push them to the main
branch: every TonyOS board with a GitHub token (web panel > System) sees the
new version in Settings > System > System update, or at startup.
Bump OS_VERSION in src/config.h first: boards only install newer versions.
"""

import argparse
import gzip
import hashlib
import json
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, ".pio", "build", "board", "firmware.bin.gz")
OUT = os.path.join(ROOT, "ota")


def version():
    with open(os.path.join(ROOT, "src", "config.h")) as f:
        m = re.search(r'#define OS_VERSION\s+"([^"]+)"', f.read())
    if not m:
        sys.exit("OS_VERSION not found in src/config.h")
    return m.group(1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--notes", default="", help="what changed, shown on the device (280 characters)")
    args = ap.parse_args()

    if not os.path.exists(BUILD):
        sys.exit("No build found. Run `pio run` first (or `make ota-release`).")
    ver = version()
    # The build must be the version in config.h (a stale build would publish the old one)
    with gzip.open(BUILD, "rb") as f:
        head = f.read(128)
    built = head[48:80].split(b"\0")[0].decode(errors="replace").lstrip("v")
    if head[:1] != b"\xe9" or head[80:112].split(b"\0")[0] != b"tonyos":
        sys.exit(f"{BUILD} isn't a TonyOS firmware image.")
    if built != ver:
        sys.exit(f"The build is {built} but src/config.h says {ver}. Run `pio run` again.")
    manifest = os.path.join(OUT, "ota.json")
    if os.path.exists(manifest):
        with open(manifest) as f:
            old = json.load(f).get("version")
        if old == ver:
            sys.exit(f"ota.json already has {ver}: boards that have it won't update. Bump OS_VERSION in src/config.h.")

    os.makedirs(OUT, exist_ok=True)
    target = os.path.join(OUT, "tonyos.bin.gz")
    shutil.copyfile(BUILD, target)
    with open(target, "rb") as f:
        data = f.read()
    info = {
        "version": ver,
        "file": "ota/tonyos.bin.gz",  # path in the repo (or "url": "https://..." for another host)
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "notes": args.notes[:280],
    }
    with open(manifest, "w") as f:
        json.dump(info, f, indent=2)
        f.write("\n")
    print(f"ota/ota.json: TonyOS {ver}, {len(data)} bytes. Commit and push ota/ to publish it.")


if __name__ == "__main__":
    main()

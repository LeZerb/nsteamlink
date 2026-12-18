#!/usr/bin/env python3
"""Writes the Homebrew Channel manifest (webosbrew/apps-repo) of a released IPK.

    scripts/webos/manifest.py build/webos/dist/<app-id>_<version>_arm.ipk

Writes <app-id>.manifest.json next to the IPK. Id, version, type, title and
description come from the appinfo.json inside the IPK. The URLs assume a GitHub
release whose tag is the version (.github/workflows/webos-release.yml).
"""
import argparse
import hashlib
import io
import json
import sys
import tarfile
from pathlib import Path


def ipk_member(data, prefix):
    """The contents of the first member of an ar archive starting with prefix."""
    if data[:8] != b"!<arch>\n":
        sys.exit("error: not an IPK (ar archive)")
    pos = 8
    while pos + 60 <= len(data):
        name = data[pos:pos + 16].decode("ascii").strip().rstrip("/")
        size = int(data[pos + 48:pos + 58])
        if name.startswith(prefix):
            return data[pos + 60:pos + 60 + size]
        pos += 60 + size + size % 2
    sys.exit(f"error: no {prefix}* in the IPK")


def appinfo(data):
    with tarfile.open(fileobj=io.BytesIO(ipk_member(data, "data.tar"))) as tar:
        for member in tar:
            parts = member.name.strip("./").split("/")
            if parts[:3] == ["usr", "palm", "applications"] and parts[4:] == ["appinfo.json"]:
                info = json.load(tar.extractfile(member))
                if info["id"] != parts[3]:
                    sys.exit(f"error: appinfo.json id {info['id']} in directory {parts[3]}")
                return info
    sys.exit("error: no appinfo.json in the IPK")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("ipk", type=Path)
    parser.add_argument("--repo", default="LeZerb/nsteamlink", help="GitHub owner/name")
    args = parser.parse_args()

    data = args.ipk.read_bytes()
    info = appinfo(data)
    source = f"https://github.com/{args.repo}"
    tag = info["version"]
    manifest = {
        "id": info["id"],
        "version": info["version"],
        "type": info["type"],
        "title": info["title"],
        "appDescription": info["appDescription"],
        "iconUri": f"https://raw.githubusercontent.com/{args.repo}/{tag}/packaging/webos/icon_large.png",
        "sourceUrl": source,
        "rootRequired": False,
        "ipkUrl": f"{source}/releases/download/{tag}/{args.ipk.name}",
        "ipkHash": {"sha256": hashlib.sha256(data).hexdigest()},
        "ipkSize": len(data),
    }
    output = args.ipk.with_name(f"{info['id']}.manifest.json")
    output.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"manifest: {output}")


if __name__ == "__main__":
    main()

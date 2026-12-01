#!/usr/bin/env python3
"""Write the fixed-format updater manifest from checked release files."""
import argparse
import hashlib
from pathlib import Path
import re


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    parser.add_argument("notes", type=Path)
    parser.add_argument("release_dir", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--file", nargs=3, action="append", default=[], metavar=("ARCH", "TARGET", "ASSET"),
                        help="include an asset under Vyriz-files/ for one architecture")
    options = parser.parse_args()
    if not re.fullmatch(r"(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}", options.version) or any(
        int(part) > 65535 for part in options.version.split(".")
    ):
        parser.error("version must be major.minor.patch")

    rows = ["VYRIZ-UPDATE-1", options.version]
    if any(arch not in {"x86", "x64"} for arch, _, _ in options.file):
        parser.error("architecture must be x86 or x64")
    safe_name = re.compile(r"[a-zA-Z0-9_.-]{1,80}")
    reserved = re.compile(r"(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])", re.IGNORECASE)

    def valid_component(value):
        return safe_name.fullmatch(value) and not value.endswith(".") and not reserved.fullmatch(value.split(".")[0])

    for arch in ("x86", "x64"):
        files = [("@app", f"Vyriz-{arch}.exe"), (f"recorder-{arch}.exe", f"recorder-{arch}.exe")]
        for extra_arch, target, asset in options.file:
            if extra_arch != arch:
                continue
            if not target.startswith("Vyriz-files/") or len(target) > 180 or not all(
                valid_component(part) for part in target.split("/")
            ) or not valid_component(asset):
                parser.error(f"invalid managed file entry {target} → {asset}")
            files.append((target, asset))
        destinations = {target.lower() for target, _ in files}
        if len(files) > 48 or len(destinations) != len(files) or len({asset.lower() for _, asset in files}) != len(files):
            parser.error(f"too many or duplicate files for {arch}")
        if any(target[:index] in destinations for target in destinations for index, char in enumerate(target) if char == "/"):
            parser.error(f"a file occupies a parent directory for {arch}")
        total = 0
        for target, asset in files:
            binary = options.release_dir / asset
            size = binary.stat().st_size
            total += size
            if not 0 < size <= 32 * 1024 * 1024 or total > 96 * 1024 * 1024:
                parser.error(f"{asset} exceeds the updater size limit")
            with binary.open("rb") as stream:
                checksum = hashlib.file_digest(stream, "sha256").hexdigest()
            rows.append(f"{arch} {target} {asset} {size} {checksum}")
    output = ("\n".join(rows) + "\n\n" + options.notes.read_text(encoding="utf-8").strip() + "\n").encode("utf-8")
    if len(output) > 48 * 1024 or b"\0" in output:
        parser.error("release notes exceed the updater metadata limit or contain a NUL byte")
    options.output.write_bytes(output)


if __name__ == "__main__":
    main()

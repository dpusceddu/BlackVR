#!/usr/bin/env python3
"""Prepare a user's Xbox disc for building and running; leave the original intact."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct

SECTOR = 2048
MAGIC = b"MICROSOFT*XBOX*MEDIA"
ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--compact", action="store_true", help="copy the used game partition into .assets/game.iso")
    args = parser.parse_args()
    source = args.iso.resolve(strict=True)
    with source.open("rb") as disc:
        for base in (0, 0x18300000):
            disc.seek(base + 32 * SECTOR)
            volume = disc.read(SECTOR)
            if volume[:len(MAGIC)] == MAGIC and volume[0x7EC:0x7EC + len(MAGIC)] == MAGIC:
                break
        else:
            raise SystemExit("No Xbox game partition found in this image")
        root_sector, root_size = struct.unpack_from("<II", volume, 20)
        entries = []
        end = 33 * SECTOR

        def directory(sector, size, prefix="", depth=0):
            nonlocal end
            if depth > 32 or size > 16 * 1024 * 1024:
                raise ValueError("Invalid Xbox directory")
            end = max(end, sector * SECTOR + size)
            disc.seek(base + sector * SECTOR)
            table = disc.read(size)
            todo, seen = [0], set()
            while todo:
                at = todo.pop()
                if at in seen or at + 14 > len(table):
                    continue
                seen.add(at)
                left, right, location, length, flags, name_len = struct.unpack_from("<HHIIBB", table, at)
                if left == 0xFFFF:
                    continue
                name = table[at + 14:at + 14 + name_len].decode("ascii")
                if any(c in name for c in "/\\") or name in (".", ".."):
                    raise ValueError("Invalid disc entry name")
                if left:
                    todo.append(left * 4)
                if right:
                    todo.append(right * 4)
                path = prefix + name
                end = max(end, location * SECTOR + length)
                entries.append((path, location, length, bool(flags & 0x10)))
                if flags & 0x10:
                    directory(location, length, path + "/", depth + 1)

        directory(root_sector, root_size)
        xbe = next((e for e in entries if e[0].lower() == "default.xbe" and not e[3]), None)
        if not xbe:
            raise SystemExit("The image has no default.xbe")
        disc.seek(base + xbe[1] * SECTOR)
        image = disc.read(xbe[2])
        if len(image) != xbe[2] or image[:4] != b"XBEH":
            raise SystemExit("The executable is incomplete or invalid")
        image_base = struct.unpack_from("<I", image, 0x104)[0]
        certificate = struct.unpack_from("<I", image, 0x118)[0] - image_base
        title = struct.unpack_from("<I", image, certificate + 8)[0]
        if title != 0x45410083:
            raise SystemExit(f"Expected Black (45410083), found {title:08X}")
        assets = ROOT / "assets"
        assets.mkdir(exist_ok=True)
        executable = assets / "default.xbe"
        if not executable.exists() or executable.read_bytes() != image:
            executable.write_bytes(image)
        target = source
        if args.compact:
            target = ROOT / ".assets" / "game.iso"
            if source == target:
                raise SystemExit("Choose the original ISO as input when compacting")
            target.parent.mkdir(exist_ok=True)
            length = (end + SECTOR - 1) // SECTOR * SECTOR
            if not target.exists() or target.stat().st_size != length:
                temporary = target.with_suffix(".iso.tmp")
                disc.seek(base)
                left = length
                with temporary.open("wb") as output:
                    while left:
                        block = disc.read(min(left, 8 * 1024 * 1024))
                        if not block:
                            raise SystemExit("The game partition extends past the input image")
                        output.write(block)
                        left -= len(block)
                temporary.replace(target)
        link = assets / "game.iso"
        if link.is_symlink():
            if link.resolve() != target:
                link.unlink()
        elif link.exists():
            raise SystemExit(f"Keep or move the existing {link} before preparing another image")
        if not link.exists():
            link.symlink_to(os.path.relpath(target, assets))
        manifest = ROOT / ".local" / "disc-files.tsv"
        manifest.parent.mkdir(exist_ok=True)
        manifest.write_text("".join(f"{p}\t{s * SECTOR}\t{n}\t{'dir' if d else 'file'}\n" for p, s, n, d in entries))
        print(f"Black USA executable: {len(image):,} bytes; SHA-1 {hashlib.sha1(image).hexdigest()}")
        print(f"Game image: {target} ({target.stat().st_size / 1024**3:.2f} GiB)")
        print(f"Prepared assets/default.xbe and assets/game.iso; {len(entries)} disc entries indexed locally")


if __name__ == "__main__":
    main()

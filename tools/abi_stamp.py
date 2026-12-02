#!/usr/bin/env python3
"""Write compiler/abi.txt: SHA-256 over the recompiler, hook/export ABI, configs, headers, and XDK layouts.

Used by release packaging scripts so routine runtime/VR updates that leave the game-code ABI unchanged
do not force players to recompile their game code.
"""
import argparse
import hashlib
import pathlib
import struct
import sys


def pe_exports(path: pathlib.Path) -> list[bytes]:
    data = path.read_bytes()
    if len(data) < 0x40:
        raise SystemExit(f"not a PE image: {path}")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off : pe_off + 4] != b"PE\0\0":
        raise SystemExit(f"not a PE image: {path}")
    num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", data, opt_off)[0]
    dd_off = opt_off + (112 if magic == 0x20B else 96)
    exp_rva, exp_sz = struct.unpack_from("<II", data, dd_off)
    if not exp_rva or not exp_sz:
        return []
    sec_off = opt_off + opt_sz
    secs = []
    for i in range(num_sec):
        o = sec_off + i * 40
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, o + 8)
        secs.append((vaddr, max(vsize, rsize), rptr))

    def rva_to_off(rva: int) -> int:
        for vaddr, span, rptr in secs:
            if vaddr <= rva < vaddr + span:
                return rptr + (rva - vaddr)
        raise SystemExit(f"unmapped RVA 0x{rva:x} in {path}")

    exp_off = rva_to_off(exp_rva)
    num_names = struct.unpack_from("<I", data, exp_off + 24)[0]
    names_rva = struct.unpack_from("<I", data, exp_off + 32)[0]
    names_off = rva_to_off(names_rva)
    out = []
    for i in range(num_names):
        nrva = struct.unpack_from("<I", data, names_off + i * 4)[0]
        no = rva_to_off(nrva)
        end = data.index(b"\0", no)
        out.append(data[no:end])
    return sorted(out)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("compiler_dir", type=pathlib.Path)
    ap.add_argument("--pe", type=pathlib.Path, default=None, help="Windows PE executable whose export names to hash")
    args = ap.parse_args()

    comp = args.compiler_dir
    h = hashlib.sha256()

    paths: list[pathlib.Path] = []
    for tool in ("xbe_recomp", "xbe_recomp.exe", "Black.hooked.h"):
        p = comp / tool
        if p.is_file():
            paths.append(p)
    for sub in ("config", "include", "xdk"):
        sub_dir = comp / sub
        if sub_dir.is_dir():
            paths.extend(sorted(p for p in sub_dir.rglob("*") if p.is_file()))
    if not paths:
        raise SystemExit(f"no compiler inputs found in {comp}")

    for p in paths:
        h.update(str(p.relative_to(comp).as_posix()).encode() + b"\0" + p.read_bytes() + b"\0")

    if args.pe is not None:
        for sym in pe_exports(args.pe):
            h.update(b"export:" + sym + b"\0")

    (comp / "abi.txt").write_text(h.hexdigest() + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())

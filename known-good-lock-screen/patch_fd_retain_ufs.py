"""Patch the diag08 UEFI FD so SEC keeps the stock XBL UFS SMMU routes.

KonaPkg/Library/PlatformSecLib/PlatformSec.c calls ArmSmmuDetach() with a
retained-stream table of six display SIDs; 0x4E0/0xE0 (UFS) are only kept when
ELISH_UFS_HANDOFF_PROBE is defined. 0x821/0x822 never match the live display
SMR (0x820/0x402 -> masked id 0x820), so they are replaced in place by
0x4E0/0xE0. Same length, FFS file has no data checksum, header untouched.
"""
import gzip
import os
import hashlib
import json
import struct
import sys
from pathlib import Path

ROOT = Path(r"C:\Users\CPB\WorkBuddy\2026-12-17-20-09-15\线上项目")
SRC = Path(os.environ.get("RETAIN_SRC", str(ROOT / "out/elish-stage6-ufsprobe4/boot-elish-stage6-diag08-ufsprobe.img")))
OUT = Path(os.environ.get("RETAIN_OUT", str(ROOT / "out/elish-stage6-ufsprobe5")))
OUT.mkdir(parents=True, exist_ok=True)
DST = OUT / "boot-elish-stage6-diag08-ufsprobe-retainufs.img"
FD_BYTES = 3145728
OLD = bytes.fromhex("200821082208200c210c220c")
NEW = bytes.fromhex("2008e004e000200c210c220c")


def main() -> None:
    d = bytearray(SRC.read_bytes())
    if d[:8] != b"ANDROID!" or struct.unpack_from("<I", d, 40)[0] != 3:
        raise SystemExit("not a v3 boot image")
    ks, rs, _, hs = struct.unpack_from("<4I", d, 8)
    kern = bytes(d[4096:4096 + ks])
    raw = gzip.decompress(kern)
    if len(raw) != FD_BYTES + 192:
        raise SystemExit(f"unexpected kernel blob {len(raw)}")
    if gzip.compress(raw, 9, mtime=0) != kern:
        raise SystemExit("gzip is not reproducible; refusing to rebuild")
    ro = 4096 + ((ks + 4095) // 4096) * 4096
    ramdisk = bytes(d[ro:ro + rs])

    fd = bytearray(raw[-FD_BYTES:])
    if fd.count(OLD) != 1:
        raise SystemExit(f"retained-stream table matches: {fd.count(OLD)}")
    at = fd.find(OLD)
    if not (0x48 <= at < 0xF000):
        raise SystemExit("table is outside the SEC file")
    fd[at:at + 12] = NEW
    raw2 = raw[:-FD_BYTES] + bytes(fd)
    kern2 = gzip.compress(raw2, 9, mtime=0)

    ks2 = len(kern2)
    struct.pack_into("<I", d, 8, ks2)
    ro2 = 4096 + ((ks2 + 4095) // 4096) * 4096
    out = bytearray(d[:4096]) + bytearray(kern2)
    out += bytes(ro2 - len(out)) + ramdisk
    DST.write_bytes(out)

    meta = {
        "source": str(SRC),
        "fd_sha256_old": hashlib.sha256(raw[-FD_BYTES:]).hexdigest(),
        "fd_sha256_new": hashlib.sha256(bytes(fd)).hexdigest(),
        "patch_offset_in_fd": hex(at),
        "old_table": OLD.hex(),
        "new_table": NEW.hex(),
        "kernel_bytes": ks2,
        "ramdisk_bytes": rs,
        "total_bytes": len(out),
        "image_sha256": hashlib.sha256(out).hexdigest(),
    }
    (OUT / "patch-retainufs.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")
    back = gzip.decompress(bytes(out[4096:4096 + ks2]))[-FD_BYTES:]
    assert back == bytes(fd) and bytes(out[ro2:ro2 + rs]) == ramdisk
    print(json.dumps(meta, indent=2))


if __name__ == "__main__":
    sys.exit(main())

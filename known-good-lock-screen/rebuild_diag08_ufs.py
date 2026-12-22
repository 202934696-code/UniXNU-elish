#!/usr/bin/env python3
"""Rebuild a RAM-only diag08 boot image with the native-geometry UFS probe kernel.

Keeps diag08's already-validated BootShim + FD byte-for-byte. Only the FAT payload
inside the UNXNFAT1 ramdisk is updated: kernel and its ADT/trustcache/vroot extras,
plus unixnu.toml. The known-good diag08 scratch-data.img is preserved.
"""
import gzip
import hashlib
import json
import os
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

from pyfatfs.PyFatFS import PyFatFS

ROOT = Path(r"C:\Users\CPB\WorkBuddy\2026-12-17-20-09-15\线上项目")
DIAG_PAYLOAD = ROOT / "ci-artifacts/elish-stage6-50603799586/ipados-17.7.11-21H461/elish/payload/payload.img"
NEW_PAYLOAD = Path(os.environ.get("UNIXNU_NEW_PAYLOAD", str(ROOT / "out/elish-full-probe/build/payload-full.img")))
DIAG_BOOT = ROOT / "out/elish-stage6/boot-elish-stage6-diag08.img"
DIAG_META = ROOT / "out/elish-stage6/boot-elish-stage6-diag08.json"
TIANO = ROOT / "tools/clangbin-merged/TianoCompress.exe"
OUT = Path(os.environ.get("UNIXNU_PROBE_OUT", str(ROOT / "out/elish-stage6-ufsprobe")))
OUT.mkdir(parents=True, exist_ok=True)

PATCHED_FAT = OUT / "payload-ufsprobe.img"
PACKED = OUT / "payload-ufsprobe.unxnfat1.img"
BOOT = OUT / "boot-elish-stage6-diag08-ufsprobe.img"
META = OUT / "boot-elish-stage6-diag08-ufsprobe.json"

MAGIC = b"UNXNFAT1"
CHUNK = 1024 * 1024
HEADER = struct.Struct("<8sQII")
ENTRY = struct.Struct("<II")
PAGE = 4096
REPLACE = [
    "/EFI/UniXNU/Payloads/kernel.macho",
    "/EFI/UniXNU/Payloads/kernel.macho.adt",
    "/EFI/UniXNU/Payloads/kernel.macho.trustcache",
    "/EFI/UniXNU/Payloads/kernel.macho.vroot",
    "/EFI/UniXNU/unixnu.toml",
]
KEEP = [
    "/EFI/UniXNU/Payloads/scratch-data.img",
]


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def file_sha(path: Path) -> str:
    return sha(path.read_bytes())


def format_fat32() -> None:
    """Create a clean 192 MiB FAT32 volume using diag08's BPB/boot code.

    The in-place updater cannot extend an existing FAT chain reliably, so the
    new volume is formatted with the same geometry and only the intended files
    are written into it. No stale cluster chain is inherited.
    """
    source = DIAG_PAYLOAD.read_bytes()
    boot = source[:512]
    reserved = struct.unpack_from("<H", boot, 14)[0]
    fats = boot[16]
    fat_sectors = struct.unpack_from("<I", boot, 36)[0]
    spc = boot[13]
    total_sectors = struct.unpack_from("<I", boot, 32)[0]
    size = total_sectors * 512
    if (reserved, fats, fat_sectors, spc) != (32, 2, 765, 4) or size != 201326592:
        raise SystemExit(f"unexpected diag08 FAT geometry: {reserved} {fats} {fat_sectors} {spc} {size}")

    fsinfo = bytearray(source[512:1024])
    struct.pack_into("<I", fsinfo, 488, 0xFFFFFFFF)
    struct.pack_into("<I", fsinfo, 492, 0xFFFFFFFF)

    fat = bytearray(fat_sectors * 512)
    struct.pack_into("<I", fat, 0, 0x0FFFFFF8)
    struct.pack_into("<I", fat, 4, 0x0FFFFFFF)
    struct.pack_into("<I", fat, 8, 0x0FFFFFF8)

    # Keep the FAT32 volume-label entry; discard all old file directory entries.
    root = bytearray(512)
    root[:32] = source[(reserved + fats * fat_sectors) * 512:(reserved + fats * fat_sectors) * 512 + 32]

    with PATCHED_FAT.open("wb") as out:
        out.truncate(size)
        for sector, data in ((0, boot), (1, fsinfo), (6, boot), (7, fsinfo)):
            out.seek(sector * 512)
            out.write(data)
        for fat_index in range(fats):
            out.seek((reserved + fat_index * fat_sectors) * 512)
            out.write(fat)
        out.seek((reserved + fats * fat_sectors) * 512)
        out.write(root)


def patch_fat() -> dict:
    format_fat32()
    src = PyFatFS(str(NEW_PAYLOAD))
    diag = PyFatFS(str(DIAG_PAYLOAD))
    dst = PyFatFS(str(PATCHED_FAT))
    wanted = {}
    try:
        adt_file = os.environ.get("UNIXNU_ADT_FILE")  # diagnostic substitute for the kernel's ADT
        kernel_file = os.environ.get("UNIXNU_KERNEL_FILE")  # diagnostic substitute for the kernel binary
        for path in REPLACE:
            if adt_file and path.endswith("kernel.macho.adt"):
                wanted[path] = Path(adt_file).read_bytes()
                continue
            if kernel_file and path == "/EFI/UniXNU/Payloads/kernel.macho":
                wanted[path] = Path(kernel_file).read_bytes()
                continue
            wanted[path] = src.readbytes(path)
        for path in KEEP:
            # The kernel looks the Data seed up by the UUID bound at build time, so the
            # seed must come from the same build as the kernel unless told otherwise.
            origin = src if os.environ.get("UNIXNU_CI_SEED") == "1" else diag
            # UNIXNU_SEED_FILE: a diagnostic substitute for the seed (for example the same seed with its
            # logical size changed) when a boot has to tell the seed's content from its declared size.
            seed_file = os.environ.get("UNIXNU_SEED_FILE")
            wanted[path] = Path(seed_file).read_bytes() if seed_file else origin.readbytes(path)
        dst.makedirs("/EFI/UniXNU/Payloads", recreate=True)
        for path, data in wanted.items():
            dst.writebytes(path, data)
    finally:
        src.close()
        diag.close()
        dst.close()

    # Reopen from disk: proves FAT chains, directory sizes and FSInfo were committed.
    check = PyFatFS(str(PATCHED_FAT))
    after = {}
    try:
        for path, data in wanted.items():
            got = check.readbytes(path)
            if got != data:
                raise SystemExit(f"FAT reopen mismatch: {path}")
            after[path] = {"bytes": len(data), "sha256": sha(data)}
    finally:
        check.close()
    return after


def pack_unxnfat1() -> dict:
    size = PATCHED_FAT.stat().st_size
    if size == 0 or size % 512:
        raise SystemExit(f"bad FAT size {size}")
    count = (size + CHUNK - 1) // CHUNK
    table_end = HEADER.size + ENTRY.size * count
    entries = []
    with tempfile.TemporaryDirectory(prefix="ufsprobe-pack-", dir=OUT) as tmp:
        work = Path(tmp)
        result = work / "result"
        chunk_path = work / "chunk"
        comp_path = work / "compressed"
        with PATCHED_FAT.open("rb") as inc, result.open("wb") as out:
            out.write(HEADER.pack(MAGIC, size, CHUNK, count))
            out.write(bytes(ENTRY.size * count))
            while data := inc.read(CHUNK):
                chunk_path.write_bytes(data)
                subprocess.run(
                    [str(TIANO), "-e", "--uefi", "-q", "-o", str(comp_path), str(chunk_path)],
                    check=True,
                    capture_output=True,
                )
                comp = comp_path.read_bytes()
                if len(comp) < 8 or table_end > out.tell():
                    raise SystemExit("invalid Tiano output or table overlap")
                entries.append((out.tell(), len(comp)))
                out.write(comp)
                out.write(bytes(-out.tell() % 8))
            out.seek(HEADER.size)
            for off, length in entries:
                out.write(ENTRY.pack(off, length))
        result.replace(PACKED)

    # Full decode round trip through the same Tiano executable used by UEFI's protocol.
    digest = hashlib.sha256()
    with PACKED.open("rb") as inc, tempfile.TemporaryDirectory(prefix="ufsprobe-verify-", dir=OUT) as tmp:
        work = Path(tmp)
        vcomp = work / "compressed"
        magic, logical, chunk_size, chunk_count = HEADER.unpack(inc.read(HEADER.size))
        if (magic, logical, chunk_size, chunk_count) != (MAGIC, size, CHUNK, count):
            raise SystemExit("packed header mismatch")
        table = [ENTRY.unpack(inc.read(ENTRY.size)) for _ in range(chunk_count)]
        if table != entries:
            raise SystemExit("packed chunk table mismatch")
        for i, (off, length) in enumerate(table):
            inc.seek(off)
            vcomp.write_bytes(inc.read(length))
            subprocess.run(
                [str(TIANO), "-d", "--uefi", "-q", "-o", str(work / "u"), str(vcomp)],
                check=True,
                capture_output=True,
            )
            plain = (work / "u").read_bytes()
            if len(plain) != min(CHUNK, size - i * CHUNK):
                raise SystemExit(f"chunk {i} decoded to {len(plain)} bytes")
            digest.update(plain)
    if digest.hexdigest() != file_sha(PATCHED_FAT):
        raise SystemExit("packed ramdisk round-trip SHA-256 mismatch")
    return {
        "bytes": PACKED.stat().st_size,
        "sha256": file_sha(PACKED),
        "logical_bytes": size,
        "chunk_count": count,
        "table_end": table_end,
        "round_trip_sha256": digest.hexdigest(),
    }


def rebuild_boot() -> dict:
    diag = bytearray(DIAG_BOOT.read_bytes())
    if diag[:8] != b"ANDROID!":
        raise SystemExit("diag08 boot magic missing")
    kernel_size, old_rs, _os_version, header_size = struct.unpack_from("<4I", diag, 8)
    header_version = struct.unpack_from("<I", diag, 40)[0]
    if header_version != 3 or header_size != 1580:
        raise SystemExit("unexpected diag08 boot header")

    ramdisk = PACKED.read_bytes()
    ramdisk_offset = PAGE + ((kernel_size + PAGE - 1) // PAGE) * PAGE
    old_meta = json.loads(DIAG_META.read_text(encoding="utf-8"))
    if kernel_size != old_meta["kernel_bytes"] or old_rs != old_meta["ramdisk_bytes"]:
        raise SystemExit("diag08 boot geometry differs from its metadata")

    # Keep every header field except ramdisk_size, and keep the complete kernel
    # blob (BootShim + diag08 FD) byte-for-byte.
    struct.pack_into("<I", diag, 12, len(ramdisk))
    prefix = bytes(diag[:ramdisk_offset])
    kernel_blob = prefix[PAGE:PAGE + kernel_size]
    fd = hashlib.sha256(gzip.decompress(kernel_blob)[-3145728:]).hexdigest()
    if fd != old_meta["fd_sha256"]:
        raise SystemExit(f"diag08 FD hash changed: {fd}")

    image = prefix + ramdisk + bytes(-(ramdisk_offset + len(ramdisk)) % PAGE)
    BOOT.write_bytes(image)

    check = BOOT.read_bytes()
    ck, crs, _, chs = struct.unpack_from("<4I", check, 8)
    if (ck, crs, chs) != (kernel_size, len(ramdisk), header_size) or struct.unpack_from("<I", check, 40)[0] != 3:
        raise SystemExit("rebuilt boot header mismatch")
    if check[PAGE:PAGE + kernel_size] != kernel_blob:
        raise SystemExit("kernel blob changed")
    if check[ramdisk_offset:ramdisk_offset + crs] != ramdisk:
        raise SystemExit("ramdisk round-trip mismatch")
    return {
        "boot_img": str(BOOT),
        "boot_img_bytes": len(image),
        "boot_img_sha256": file_sha(BOOT),
        "header_version": 3,
        "header_bytes": header_size,
        "kernel_bytes": kernel_size,
        "kernel_sha256": sha(kernel_blob),
        "fd_bytes": 3145728,
        "fd_sha256": fd,
        "ramdisk_bytes": len(ramdisk),
        "ramdisk_sha256": sha(ramdisk),
    }


def main():
    files = patch_fat()
    packed = pack_unxnfat1()
    boot = rebuild_boot()
    meta = {
        **boot,
        "ramdisk": packed,
        "payload_files": files,
        "base": {
            "boot": str(DIAG_BOOT),
            "boot_sha256": file_sha(DIAG_BOOT),
            "fd_sha256": json.loads(DIAG_META.read_text(encoding="utf-8"))["fd_sha256"],
        },
        "change": "diag08 BootShim + validated FD retained; payload FAT updated with native-128GB UFS probe kernel, ADT, trustcache, vroot and probe kernel args; diag08 scratch-data preserved.",
        "safety": "RAM-only fastboot boot candidate. No flash, erase or persistent write.",
    }
    META.write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(meta, indent=2))


if __name__ == "__main__":
    main()

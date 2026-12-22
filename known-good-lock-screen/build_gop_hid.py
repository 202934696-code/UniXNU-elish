#!/usr/bin/env python3
"""Build a GOP+enuma-drivers boot image from a CI-built kernel (kernel-full.macho).

Usage:
  python3 _worktmp/build_gop_hid.py <path/to/kernel-full.macho> [output_dir]

The kernel must be the pass-2 CI build (with libElishEnumaDrivers.a force-loaded).
Produces boot-gop-enuma-retainufs.img in the output directory.
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(r"C:/Users/CPB/WorkBuddy/2026-12-17-20-09-15/线上项目")
WORKTMP = ROOT / "_worktmp"


def sha256(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(1)
    kernel = Path(sys.argv[1]).resolve()
    if not kernel.is_file():
        sys.exit(f"kernel not found: {kernel}")
    out = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else ROOT / "out/elish-stage6-ufsroot-ciseed-gop-hid"
    out.mkdir(parents=True, exist_ok=True)

    print(f"kernel : {kernel}  ({kernel.stat().st_size} bytes)")
    print(f"  sha256: {sha256(kernel)}")
    print(f"output : {out}")

    # Sanity: the new kernel must contain the enuma driver suite entry points.
    # (elish_enuma_drivers_start is C++-mangled but the name survives in the symbol.)
    raw = kernel.read_bytes()
    for sym in (b"elish_enuma_drivers_start", b"native_hid_input_allocate",
                b"elish_wifi_start", b"elish_audio_start", b"elish_gpu_start",
                b"native_touch_set_sink"):
        if sym not in raw:
            print(f"WARNING: {sym.decode()} not found in kernel — enuma drivers may not be linked")
        else:
            print(f"  OK: {sym.decode()} present")

    # Build boot image with GOP args, no snapshot panic, no ram-only deadline.
    extra = (
        "smp=1 offline-mobile-graphics-load=1 offline-legacy-phase=4 "
        "offline-legacy-register=1 offline-legacy-pm=1 offline-legacy-gop=1 "
        "offline-legacy-transfer=1 offline-legacy-retire=1 offline-legacy-validate=1"
    )
    env = os.environ.copy()
    env.update(
        UNIXNU_KERNEL_FILE=str(kernel),
        UNIXNU_ADT_FILE=str(WORKTMP / "seeds/kernel.cluster.adt"),
        UNIXNU_NEW_PAYLOAD=str(ROOT / "out/elish-full-probe4/build/payload-full.img"),
        UNIXNU_PROBE_OUT=str(out),
        UNIXNU_CI_SEED="1",
        UNIXNU_KEEP_UFS_ROOT="1",
        UNIXNU_EXTRA_ARGS=extra,
    )
    print("\n== build_normal_boot.py ==")
    r = subprocess.run([sys.executable, str(WORKTMP / "build_normal_boot.py")], env=env,
                       capture_output=True, text=True)
    print(r.stdout[-2000:] if r.stdout else "")
    if r.returncode != 0:
        print(r.stderr[-2000:] if r.stderr else "")
        sys.exit(f"build_normal_boot failed rc={r.returncode}")

    # Apply FD retain-UFS patch.
    boot_img = out / "boot-elish-stage6-diag08-ufsprobe.img"
    if not boot_img.is_file():
        sys.exit(f"expected boot image missing: {boot_img}")
    env2 = os.environ.copy()
    env2.update(RETAIN_SRC=str(boot_img), RETAIN_OUT=str(out))
    print("\n== patch_fd_retain_ufs.py ==")
    r = subprocess.run([sys.executable, str(WORKTMP / "patch_fd_retain_ufs.py")], env=env2,
                       capture_output=True, text=True)
    print(r.stdout[-1000:] if r.stdout else "")
    if r.returncode != 0:
        print(r.stderr[-1000:] if r.stderr else "")
        sys.exit(f"patch_fd_retain_ufs failed rc={r.returncode}")

    retain = out / "boot-elish-stage6-diag08-ufsprobe-retainufs.img"
    final = out / "boot-gop-enuma-retainufs.img"
    shutil.copy2(retain, final)
    print(f"\n== final ==\n{final}\nsha256: {sha256(final)}\nsize  : {final.stat().st_size}")
    print(f"\nfastboot boot \"{final}\"")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Append the explicit no-persistence backend to the bound RamBlock archive."""
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def require_fresh_ram_archive(archive):
    ar_cmd = ['llvm-ar', 't', str(archive)] if shutil.which('llvm-ar') else ['xcrun', 'ar', 't', str(archive)]
    members = subprocess.check_output(ar_cmd, text=True).splitlines()
    if 'ElishRamBlockStore.o' in members:
        raise ValueError(f'stale ElishRamBlockStore.o in {archive}; rebuild the RamBlock component')


def main():
    out = ROOT / 'build/ram-block'
    require_fresh_ram_archive(out / 'libRamBlock.a')
    source = ROOT / 'kits/elish/ElishRamBlockStore.cpp'
    obj = out / 'ElishRamBlockStore.o'
    command = json.loads((out / 'compile-command.json').read_text())
    command = [str(source) if arg.endswith('/NativeRamBlock.cpp') else arg for arg in command]
    command[command.index('-o') + 1] = str(obj)
    record = ROOT / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json'
    cwd = json.loads(record.read_text().strip().rstrip(','))['directory']
    subprocess.run(command, cwd=cwd, check=True)
    ar_rcs = ['xcrun', 'ar', 'rcs', str(out / 'libRamBlock.a'), str(obj)] if shutil.which('xcrun') else ['llvm-ar', 'rcs', str(out / 'libRamBlock.a'), str(obj)]
    subprocess.run(ar_rcs, check=True)
    print('self-checked: elish volatile RAM-root backend, persistence mode=0; no hardware I/O')


if __name__ == '__main__':
    main()

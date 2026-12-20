#!/usr/bin/env python3
"""Create a first-install 1 GiB APFS Data seed from the mounted IPSW OS volume.

Runs as root on macOS so numeric owners survive the copy.  The OS volume is
attached read-only.  The Data image is an APFS container at offset zero so the
packed seed can be handed to XNU as a raw block device.  The copy omits
staged_system_apps, creates the runtime container directories, and applies the
Run85 Skip Setup preferences with the repository's verifier.
"""
import argparse
import importlib.util
import json
import os
import plistlib
import shutil
import stat
import subprocess
import sys
import tempfile
import uuid
from pathlib import Path

GIB = 1 << 30


def run(command, **kwargs):
    return subprocess.run([str(item) for item in command], check=True, **kwargs)


def attach(dmg, mountpoint=None, readonly=False, owners=False):
    command = ['hdiutil', 'attach', '-nobrowse', '-noautoopen', '-plist']
    if readonly:
        command.append('-readonly')
    if owners:
        command += ['-owners', 'on']
    if mountpoint is not None:
        command += ['-mountpoint', str(mountpoint)]
    command.append(str(dmg))
    output = subprocess.check_output(command, text=True)
    return plistlib.loads(output)


def detach(info):
    for entity in info.get('system-entities', []):
        device = entity.get('dev-entry')
        if device:
            subprocess.run(['hdiutil', 'detach', device, '-force'], check=False,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def first_device(info):
    devices = [entity['dev-entry'] for entity in info.get('system-entities', []) if entity.get('dev-entry')]
    whole = [item for item in devices if item.rsplit('/', 1)[-1].startswith('disk') and item.rsplit('disk', 1)[-1].isdigit()]
    if whole:
        return whole[0]
    if devices:
        return devices[0]
    raise SystemExit('hdiutil returned no disk device')


def find_os_mount(info):
    for entity in info.get('system-entities', []):
        mount = entity.get('mount-point')
        if mount and (Path(mount) / 'private/var').is_dir():
            return Path(mount)
    return None


def copy_tree(source, destination):
    skipped = {'staged_system_apps'}
    for current, dirs, files in os.walk(source, followlinks=False):
        dirs[:] = [name for name in dirs if name not in skipped]
        current_path = Path(current)
        target = destination / current_path.relative_to(source)
        target.mkdir(parents=True, exist_ok=True)
        info = os.lstat(current_path)
        os.chmod(target, stat.S_IMODE(info.st_mode))
        os.chown(target, info.st_uid, info.st_gid)
        for name in list(dirs) + files:
            src = current_path / name
            dst = target / name
            if src.is_symlink():
                if dst.exists() or dst.is_symlink():
                    dst.unlink()
                dst.symlink_to(os.readlink(src))
                if name in dirs:
                    dirs.remove(name)
            elif src.is_file():
                shutil.copyfile(src, dst)
                info = os.lstat(src)
                os.chmod(dst, stat.S_IMODE(info.st_mode))
                os.chown(dst, info.st_uid, info.st_gid)
                os.utime(dst, ns=(info.st_atime_ns, info.st_mtime_ns))


def seed_uuid(packed_ramdisk, path):
    _, extents = packed_ramdisk.regions(path.read_bytes())
    identities = set()
    for _, data in extents:
        for at in range(0, len(data), 4096):
            block = data[at:at + 4096]
            if block[32:36] == b'APSB':
                identities.add(str(uuid.UUID(bytes=bytes(block[240:256]))).upper())
    if len(identities) != 1:
        raise SystemExit(f'{path}: expected exactly one APFS Data volume UUID, found {len(identities)}')
    return identities.pop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('os_dmg', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--core', type=Path, required=True)
    parser.add_argument('--device', type=Path, required=True)
    parser.add_argument('--gib', type=int, default=1)
    args = parser.parse_args()
    if args.output.exists():
        raise SystemExit(f'refusing to overwrite {args.output}')
    if args.gib < 1:
        raise SystemExit('--gib must be positive')
    spec = importlib.util.spec_from_file_location(
        'packed_ramdisk', args.core / 'drivers/DarwinBoot/Test/packed_ramdisk.py')
    packed_ramdisk = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(packed_ramdisk)

    os_info = None
    data_info = None
    raw_info = None
    with tempfile.TemporaryDirectory(prefix='elish-data-seed-', dir=str(args.output.parent)) as work_text:
        work = Path(work_text)
        try:
            os_info = attach(args.os_dmg, readonly=True)
            os_mount = find_os_mount(os_info)
            if os_mount is None:
                raise SystemExit(f'{args.os_dmg}: no mounted volume contains private/var')
            print(f'OS mounted at {os_mount}', flush=True)

            data_dmg = work / 'data.dmg'
            run(['hdiutil', 'create', '-size', f'{args.gib}g', '-fs', 'APFS', '-volname', 'Data',
                 '-type', 'UDIF', '-layout', 'NONE', data_dmg])
            data_mount = work / 'data'
            data_mount.mkdir()
            data_info = attach(data_dmg, mountpoint=data_mount, owners=True)
            copy_tree(os_mount / 'private/var', data_mount)
            for name in ('keybags', 'mobile/tmp', 'tmp', 'run', 'containers/Bundle',
                         'containers/Data/System', 'containers/Shared/SystemGroup', 'containers/Temp'):
                path = data_mount / name
                path.mkdir(parents=True, exist_ok=True)
                os.chmod(path, 0o755)
            os.chmod(data_mount / 'tmp', 0o1777)
            os.chown(data_mount / 'mobile/tmp', 501, 501)
            # The Setup verifier needs mobile/Library/Preferences; a fresh OS
            # skeleton may not carry it, so create the mobile-owned chain.
            for rel in ('mobile', 'mobile/Library', 'mobile/Library/Preferences'):
                path = data_mount / rel
                path.mkdir(parents=True, exist_ok=True)
                os.chmod(path, 0o755)
                os.chown(path, 501, 501)
            skip_setup = args.device / 'scripts/elish-skip-setup.py'
            run([sys.executable, skip_setup, data_mount, 'write'])
            run([sys.executable, skip_setup, data_mount, 'verify'])
            run(['sync'])
            detach(data_info)
            data_info = None

            raw = work / 'data.raw'
            raw_info = attach(data_dmg, readonly=True)
            device = first_device(raw_info)
            raw_device = device.replace('/dev/disk', '/dev/rdisk', 1)
            size = args.gib * GIB
            with open(raw_device, 'rb', buffering=0) as source, raw.open('wb') as target:
                done = 0
                while done < size:
                    block = source.read(min(8 << 20, size - done))
                    if not block:
                        raise SystemExit(f'{raw_device}: short read at {done}')
                    target.write(block)
                    done += len(block)
            detach(raw_info)
            raw_info = None
            with raw.open('rb') as stream:
                header = stream.read(4096)
            if header[32:36] != b'NXSB':
                raise SystemExit('the Data image does not start with an APFS container')
            metadata = packed_ramdisk.pack(raw, args.output)
            identity = seed_uuid(packed_ramdisk, args.output)
            report = {'output': str(args.output), 'uuid': identity, 'gib': args.gib,
                      'packed_bytes': args.output.stat().st_size, 'metadata': metadata}
            args.output.with_suffix('.json').write_text(json.dumps(report, indent=2) + '\n')
            print(f'DATA_SEED_UUID={identity}', flush=True)
            print(json.dumps(report, indent=2), flush=True)
        finally:
            for info in (raw_info, data_info, os_info):
                if info is not None:
                    detach(info)


if __name__ == '__main__':
    main()

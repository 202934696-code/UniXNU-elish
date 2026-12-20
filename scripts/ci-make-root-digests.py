#!/usr/bin/env python3
"""Build the 21H461 RootPolicies digest bundle directly from the OS and SystemOS DMGs.

The boot payload never contains the 9.4 GiB userdata-root.img; it only needs the
per-32 KiB SHA-256 tables and the two SHNGROOT manifest digests.  Streaming the
raw disks avoids writing that image on a small CI runner.
"""
import argparse
import hashlib
import json
import plistlib
import re
import struct
import subprocess
from pathlib import Path

CHUNK = 32 * 1024
MIB = 1 << 20
WINDOWS = (('OS', 6077580800), ('SystemOS', 3303014400))


def align_mib(value):
    return (value + MIB - 1) // MIB * MIB


def attach_raw(dmg):
    output = subprocess.check_output(
        ['hdiutil', 'attach', '-nomount', '-readonly', '-noautoopen', '-plist', str(dmg)],
        text=True)
    info = plistlib.loads(output)
    devices = [entity['dev-entry'] for entity in info.get('system-entities', []) if entity.get('dev-entry')]
    if not devices:
        raise SystemExit(f'{dmg}: hdiutil returned no disk device')
    whole = [item for item in devices if re.fullmatch(r'/dev/disk\d+', item)]
    device = whole[0] if whole else devices[0]
    if '/disk' not in device:
        raise SystemExit(f'{dmg}: unexpected device {device}')
    raw = device.replace('/dev/disk', '/dev/rdisk', 1)
    return device, raw


def detach(device):
    subprocess.run(['hdiutil', 'detach', device, '-force'], check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def raw_size(dmg):
    info = subprocess.check_output(['hdiutil', 'imageinfo', '-plist', str(dmg)], text=True)
    return plistlib.loads(info)['Size Information']['Total Bytes']


def digest_window(dmg, size):
    actual = raw_size(dmg)
    if actual != size:
        raise SystemExit(f'{dmg}: raw disk is {actual} bytes, expected the pinned {size}')
    device, raw = attach_raw(dmg)
    try:
        table = bytearray()
        overall = hashlib.sha256()
        done = 0
        with open(raw, 'rb', buffering=0) as stream:
            while done < size:
                want = min(8 * MIB, size - done)
                block = stream.read(want)
                if len(block) != want:
                    raise SystemExit(f'{dmg}: short raw read at {done}: {len(block)} of {want}')
                overall.update(block)
                for offset in range(0, len(block), CHUNK):
                    piece = block[offset:offset + CHUNK]
                    if len(piece) != CHUNK and done + offset + len(piece) != size:
                        raise SystemExit(f'{dmg}: partial chunk at {done + offset}')
                    table.extend(hashlib.sha256(piece).digest())
                done += len(block)
        return bytes(table), overall.digest()
    finally:
        detach(device)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('os_dmg', type=Path)
    parser.add_argument('systemos_dmg', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)

    tables = []
    entries = []
    manifests = []
    offset = MIB
    for (name, size), dmg in zip(WINDOWS, (args.os_dmg, args.systemos_dmg)):
        print(f'{name}: streaming {size} bytes from {dmg}', flush=True)
        table, raw_digest = digest_window(dmg, size)
        expected_chunks = (size + CHUNK - 1) // CHUNK
        if len(table) != expected_chunks * 32:
            raise SystemExit(f'{name}: unexpected chunk table size')
        entry = struct.pack('<32sQQII32s40s', name.encode(), offset, size, 512, 1, raw_digest, bytes(40))
        tables.append(table)
        entries.append(entry)
        manifests.append(hashlib.sha384(b'SHNGROOT.v1\0' + entry).digest())
        print(f'{name}: {expected_chunks} chunks at {offset:#x}, {size} bytes, '
              f'SHA-256 {raw_digest.hex()}, table SHA-256 {hashlib.sha256(table).hexdigest()}', flush=True)
        offset += align_mib(size)

    first = 32 + 16 * len(tables)
    second = first + len(tables[0])
    bundle = struct.pack('<8s7Q', b'VROOTB01', 1, len(tables), second + len(tables[1]),
                         first, len(tables[0]), second, len(tables[1])) + b''.join(tables)
    digest = hashlib.sha256(bundle).digest()
    constants = {'kRootDigestsSha256': digest,
                 'kOsManifestSha384': manifests[0], 'kSystemOsManifestSha384': manifests[1]}
    (args.output / 'elish-root-digests.bin').write_bytes(bundle)
    (args.output / 'elish-root-digests.h').write_text(
        f'constexpr size_t kVerifiedChunk = {CHUNK};\n' + ''.join(
            f'constexpr uint8_t {name}[] = {{' + ', '.join(f'{byte:#04x}' for byte in value) + '};\n'
            for name, value in constants.items()))
    report = {'bundle_bytes': len(bundle), 'bundle_sha256': digest.hex(),
              'os_manifest_sha384': manifests[0].hex(),
              'systemos_manifest_sha384': manifests[1].hex()}
    (args.output / 'elish-root-digests.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'RootPolicies: {len(bundle)} bytes, SHA-256 {digest.hex()}', flush=True)
    print(json.dumps(report, indent=2), flush=True)


if __name__ == '__main__':
    main()

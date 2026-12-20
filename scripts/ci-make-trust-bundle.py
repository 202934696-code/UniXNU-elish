#!/usr/bin/env python3
"""Bundle the two unchanged 21H461 original trust modules from IPSW components.

StaticTrustCache is already a version-2 module.  Cryptex1,SystemTrustCache is
the original IM4P-wrapped System module; its payload is extracted without
modifying a byte.  The result must match the unchanged target bundle hash
7416ca4f8377146626bb284e2133c76bee6cb4e3ee0af5d648b186235a7323a7.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

STATIC_SHA256 = 'da88460e6e513438d5307e5c526f76497a74754476a24da29f239f0c90120fc2'
SYSTEM_SHA256 = 'd121ba89167e03aafd00fa687c30cd8ebc4ccafd10c1408adb2ba3de12403651'
BUNDLE_SHA256 = '7416ca4f8377146626bb284e2133c76bee6cb4e3ee0af5d648b186235a7323a7'


def der(data, at):
    if at + 2 > len(data):
        raise ValueError('truncated DER')
    tag, size = data[at:at + 2]
    at += 2
    if size & 128:
        count = size & 127
        if not 0 < count <= 4 or at + count > len(data):
            raise ValueError('invalid DER length')
        size = int.from_bytes(data[at:at + count], 'big')
        at += count
    if at + size > len(data):
        raise ValueError('DER exceeds input')
    return tag, data[at:at + size], at + size


def unwrap_im4p(data, magic):
    tag, sequence, end = der(data, 0)
    fields, cursor = [], 0
    while cursor < len(sequence):
        kind, value, cursor = der(sequence, cursor)
        fields.append((kind, value))
    if (tag != 0x30 or end != len(data) or [kind for kind, _ in fields] != [0x16, 0x16, 0x16, 4]
            or fields[0][1] != b'IM4P' or fields[1][1] != magic):
        raise SystemExit(f'trust cache is not the original IM4P {magic!r}')
    return fields[3][1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('static_trustcache', type=Path)
    parser.add_argument('system_trustcache', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()

    static = unwrap_im4p(args.static_trustcache.read_bytes(), b'trst')
    system = unwrap_im4p(args.system_trustcache.read_bytes(), b'trcs')
    for name, module, expected in (('Static', static, STATIC_SHA256), ('System', system, SYSTEM_SHA256)):
        digest = hashlib.sha256(module).hexdigest()
        if digest != expected:
            raise SystemExit(f'{name} trust module differs from 21H461: {digest}')
        if struct.unpack_from('<I', module)[0] != 2 or len(module) != 24 + struct.unpack_from('<I', module, 20)[0] * 24:
            raise SystemExit(f'{name} trust module has an unexpected layout')
    bundle = struct.pack('<3I', 2, 12, 12 + len(static)) + static + system
    digest = hashlib.sha256(bundle).hexdigest()
    if digest != BUNDLE_SHA256:
        raise SystemExit(f'unchanged trust bundle hash differs: {digest}')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(bundle)
    report = {'bundle_sha256': digest, 'bundle_bytes': len(bundle),
              'static_sha256': STATIC_SHA256, 'system_sha256': SYSTEM_SHA256,
              'original_modules_modified': False}
    args.output.with_suffix('.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()

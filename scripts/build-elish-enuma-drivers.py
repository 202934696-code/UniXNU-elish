#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build the enuma-derived driver suite for elish (touch/buttons/power/audio/wifi/GPU).

Follows wh1stl3/UniXNU-enuma profiles/enuma/real-bindings.py build_hid() recipe:
NativeHidInput (deferred metaclass init + audited ABI bindings), the real
touch/buttons drivers, battery/backlight, CS35L41 speaker audio, QCA6390 Wi-Fi
and the Adreno A650 GPU stack, packed into one libElishEnumaDrivers.a.

Run from the assembled XNU tree (board.toml archive contract). Gates:
  UNIXNU_ELISH_ENUMA_DRIVERS=1          build (set by ci-full.sh pass 2)
  UNIXNU_ELISH_ENUMA_DRIVERS_REFERENCE  prelinked 21H461 kernel.macho (pass-1)
"""
import argparse
import hashlib
import json
import os
import runpy
import shutil
import struct
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parents[1]          # assembled tree
DEVICE = Path(os.environ.get('UNIXNU_DEVICE', ROOT)).resolve()
RECORD = Path('build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json')
HID_REVISION = 'UniXNU/ShengHidInput NativeHidInput.cpp (21H461)'
HID_HASH = '7e4c5104814f2e773d5be13d092dec53ee44ba5a61a81264b229780406e86b72'
ROOTS = ['com.apple.iokit.IOHIDFamily', 'com.apple.iokit.IOHIDEventDriver']
SYMBOLS = ['_elish_enuma_drivers_start', '_native_hid_input_allocate',
           '_native_hid_live_checkpoint', '_native_touch_set_sink',
           '__GLOBAL__sub_I_NativeHidInput.cpp', '__ZTV14NativeHidInput']
INITIALIZER = '__GLOBAL__sub_I_NativeHidInput.cpp'
ACCEL_INITIALIZER = '__GLOBAL__sub_I_NativeAdrenoAccelerator.cpp'
ADRENO_BINDINGS = {
    '__ZN15IOAcceleratorES10gMetaClassE': 0xfffffff006aeb688,
    '__ZN15IOAcceleratorESC2EPK11OSMetaClass': 0xfffffff004bd3b20,
    '__ZN15IOAcceleratorESD2Ev': 0xfffffff004bd3b64,
}


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def tool(name):
    found = shutil.which(name)
    if not found and shutil.which('xcrun'):
        result = subprocess.run(['xcrun', '--find', name], capture_output=True, text=True)
        if not result.returncode:
            found = result.stdout.strip()
    require(found, f'Missing tool: {name}')
    return found


def run(tag, argv, cwd, output):
    result = subprocess.run(list(map(str, argv)), cwd=cwd, capture_output=True, timeout=600)
    log = output / 'logs' / (tag + '.log')
    log.parent.mkdir(parents=True, exist_ok=True)
    log.write_bytes(result.stdout + result.stderr)
    if result.returncode:
        tail = (result.stdout + result.stderr).decode(errors='replace')[-4000:]
        raise SystemExit(f'{log}: {tail}')
    print(tag, flush=True)


# ---- Mach-O helpers (same shape as build-enuma-r23-hid-standin.py) ----

def macho(blob):
    magic, = struct.unpack_from('<I', blob)
    require(magic in (0xfeedfacf, 0xcffaedfe), 'not a Mach-O')
    endian = '<' if magic == 0xfeedfacf else '>'
    fmt = endian + 'IIIIIIII'
    _, cputype, _, _, ncmds, sizeofcmds, _, _ = struct.unpack_from(fmt, blob, 4)
    at, commands = 32, []
    for _ in range(ncmds):
        cmd, size = struct.unpack_from(endian + 'II', blob, at)
        commands.append((cmd, at, size))
        at += size
    segments = []
    for cmd, at, _ in commands:
        if cmd != 0x19:
            continue
        segname = blob[at + 8:at + 24].split(b'\0')[0].decode()
        vmaddr, vmsize, fileoff, filesize = struct.unpack_from(endian + 'QQQQ', blob, at + 24)
        nsects, = struct.unpack_from(endian + 'I', blob, at + 64)
        sections = []
        sa = at + 72
        for _ in range(nsects):
            sectname = blob[sa:sa + 16].split(b'\0')[0].decode()
            seg = blob[sa + 16:sa + 32].split(b'\0')[0].decode()
            saddr, ssize, soff = struct.unpack_from(endian + 'QQI', blob, sa + 32)
            sections.append({'name': sectname, 'seg': seg, 'va': saddr, 'size': ssize,
                             'fileoff': soff, 'command_offset': sa})
            sa += 80
        segments.append({'name': segname, 'va': vmaddr, 'size': vmsize,
                         'fileoff': fileoff, 'filesize': filesize, 'sections': sections})
    return {'endian': endian, 'commands': commands, 'segments': segments}


def sections(image):
    return [s for segment in image['segments'] for s in segment['sections']]


def symbols(blob, image):
    cmd = next(at for kind, at, _ in image['commands'] if kind == 2)
    table, count, strings, _ = struct.unpack_from('<4I', blob, cmd + 8)
    result = []
    for i in range(count):
        ix, kind, section, _, va = struct.unpack_from('<IBBHQ', blob, table + i * 16)
        name = blob[strings + ix:blob.index(b'\0', strings + ix)].decode()
        result.append((name, kind, section, va))
    return table, result


def view(blob, image):
    def read(va, length):
        offset = backed_offset(image['segments'], va, length, len(blob))
        return blob[offset:offset + length]
    return read


def backed_offset(segments, va, length, total):
    for segment in segments:
        if segment['va'] <= va and va + length <= segment['va'] + segment['size']:
            offset = segment['fileoff'] + (va - segment['va'])
            require(offset + length <= total, 'extent outside file')
            return offset
    raise SystemExit(f'va {va:#x} not backed')


# ---- donor / object qualification (same gates as enuma r23) ----

def check_donor(path, plan):
    blob = path.read_bytes()
    require(sha(blob) == plan['candidate_sha256'], 'reference kernel.json mismatch')
    require(ROOTS[0] in plan['components'] and ROOTS[1] in plan['codeless_components'],
            'reference lacks the original HID roots')
    image = macho(blob)
    read = view(blob, image)
    names = {name: va for va, ns in exports(blob, image).items() for name in ns}
    extent, = [x for x in plan['extents'] if x['module'] == ROOTS[0] and x['segment'] == '__TEXT_EXEC']
    require(sha(read(extent['va'], extent['size'])) == plan['original_executable_sha256'][ROOTS[0]] == HID_HASH,
            'original IOHIDFamily instructions must match the pinned 21H461 code')
    vptr = 0xfffffff005d045c0
    methods = struct.unpack('<207Q', read(vptr, 207 * 8))
    base = struct.unpack('<168Q', read(names['__ZTV9IOService'] + 16, 168 * 8))
    require([i for i in range(168) if methods[i] != base[i]] == [
        0, 1, 7, 12, 14, 21, 23, 76, 81, 82, 86, 87, 91, 92, 93, 101, 132, 140],
        'original IOHIDDevice overrides moved')
    require(all(methods) and
            [i for i, va in enumerate(methods) if va == names['___cxa_pure_virtual']] == [180],
            'unexpected pure slot')
    require(read(vptr + 207 * 8, 24) == bytes(24), 'vtable size changed')
    fixed = {'__ZN11IOHIDDeviceC2EPK11OSMetaClass': 0xfffffff004ad94f8,
             '__ZN11IOHIDDeviceD2Ev': 0xfffffff004ad9518,
             '__ZN11IOHIDDevice10gMetaClassE': 0xfffffff006ae6fa0,
             '__ZTV11IOHIDDevice': vptr - 16}
    # IOAcceleratorES bindings must still land on the original 21H461 symbols.
    for symbol, va in ADRENO_BINDINGS.items():
        require(names.get(symbol) == va,
                f'IOAcceleratorES binding moved: {symbol} is {names.get(symbol)} not {va:#x}')
    return names, methods, fixed, read


def exports(blob, image):
    # Group defined absolute/section symbols by address (same filter as
    # build-elish-touch-hid.py object_symbols: kind & 0xee in (2, 14)).
    _, entries = symbols(blob, image)
    grouped = {}
    for name, kind, _, va in entries:
        if kind & 0x0e in (0x02, 0x0e):
            grouped.setdefault(va, []).append(name)
    return grouped


def check_object(raw, donor):
    image = macho(raw)
    _, syms = symbols(raw, image)
    vt, = [va for name, _, _, va in syms if name == '__ZTV14NativeHidInput']
    sec, = [s for s in sections(image) if s['va'] <= vt < s['va'] + s['size']]
    rels = {}
    start, count = struct.unpack_from('<2I', raw, sec['command_offset'] + 56)
    for i in range(count):
        offset, bits = struct.unpack_from('<2I', raw, start + 8 * i)
        if bits >> 27 & 1 and bits >> 28 == 0 and bits >> 25 & 3 == 3:
            rels[sec['va'] + offset] = syms[bits & 0xffffff][0]
    table = [rels[vt + 16 + i * 8] for i in range(207)]
    require(vt + 16 + 207 * 8 not in rels, 'unexpected trailing vtable slot')
    names, methods, fixed, _ = donor
    bindings, owned = dict(fixed), []
    for slot, name in enumerate(table):
        if name.startswith(('__ZN14NativeHidInput', '__ZNK14NativeHidInput')):
            owned.append(slot)
        elif '11IOHIDDevice' in name:
            bindings[name] = methods[slot]
        else:
            require(slot < 168 and names.get(name) == methods[slot], f'inherited slot {slot}: {name}')
    require(owned == [0, 1, 7, 14, 86, 87, 111, 171, 173, 180], f'owned HID slots: {owned}')
    require({name for name, kind, _, _ in syms if kind == 1 and '11IOHIDDevice' in name} == bindings.keys(),
            'unbound IOHIDDevice imports')
    return bindings, table, owned


def late_init(path):
    # Linux llvm-objcopy cannot globalize Mach-O symbols. Keep DYSYMTAB ranges
    # and external relocation indexes coherent (Orange Pi 5 builder pattern).
    blob = bytearray(path.read_bytes())
    image = macho(blob)
    table, entries = symbols(blob, image)
    dys = next(at for kind, at, _ in image['commands'] if kind == 0xb)
    local, count, ext, next_, _, _ = struct.unpack_from('<6I', blob, dys + 8)
    i, = [i for i, (name, _, _, _) in enumerate(entries) if name == INITIALIZER]
    last = local + count - 1
    require(local <= i <= last and ext == last + 1 and entries[i][1] == 0x0e, 'initializer not local')
    a, b = table + 16 * i, table + 16 * last
    if i != last:
        blob[a:a + 16], blob[b:b + 16] = blob[b:b + 16], blob[a:a + 16]
        remap = {i: last, last: i}
        for section in sections(image):
            start, n = struct.unpack_from('<2I', blob, section['command_offset'] + 56)
            for at in range(start, start + 8 * n, 8):
                offset, bits = struct.unpack_from('<2I', blob, at)
                require(not offset >> 31, 'scattered relocation')
                if bits >> 27 & 1 and (index := bits & 0xffffff) in remap:
                    struct.pack_into('<I', blob, at + 4, bits & ~0xffffff | remap[index])
        start, n = struct.unpack_from('<2I', blob, dys + 56)
        for at in range(start, start + 4 * n, 4):
            index, = struct.unpack_from('<I', blob, at)
            if index in remap:
                struct.pack_into('<I', blob, at, remap[index])
    blob[b + 4] |= 1
    struct.pack_into('<4I', blob, dys + 8, local, count - 1, last, next_ + 1)
    require(not any(s['name'] == '__mod_init_func' for s in sections(image)), 'mod_init left')
    path.write_bytes(blob)


def late_globalize(path, symbol):
    blob = bytearray(path.read_bytes())
    image = macho(blob)
    table, entries = symbols(blob, image)
    dys = next(at for kind, at, _ in image['commands'] if kind == 0xb)
    local, count, ext, next_, _, _ = struct.unpack_from('<6I', blob, dys + 8)
    i, = [i for i, (name, _, _, _) in enumerate(entries) if name == symbol]
    last = local + count - 1
    require(local <= i <= last and ext == last + 1, 'initializer not local')
    a, b = table + 16 * i, table + 16 * last
    if i != last:
        blob[a:a + 16], blob[b:b + 16] = blob[b:b + 16], blob[a:a + 16]
        remap = {i: last, last: i}
        for section in sections(image):
            start, n = struct.unpack_from('<2I', blob, section['command_offset'] + 56)
            for at in range(start, start + 8 * n, 8):
                offset, bits = struct.unpack_from('<2I', blob, at)
                if bits >> 27 & 1 and (index := bits & 0xffffff) in remap:
                    struct.pack_into('<I', blob, at + 4, bits & ~0xffffff | remap[index])
        start, n = struct.unpack_from('<2I', blob, dys + 56)
        for at in range(start, start + 4 * n, 4):
            index, = struct.unpack_from('<I', blob, at)
            if index in remap:
                struct.pack_into('<I', blob, at, remap[index])
    blob[b + 4] |= 1
    struct.pack_into('<4I', blob, dys + 8, local, count - 1, last, next_ + 1)
    path.write_bytes(blob)


# ---- compile record replay (enuma compile_cxx / compile_c) ----

def compile_cxx(record, src, obj, objdir, call):
    args = iter(record['arguments'])
    cmd = []
    for arg in args:
        if arg == record['file']:
            cmd.append(str(src))
        elif arg == '-o':
            next(args)
            cmd.extend(('-o', str(obj)))
        elif arg in ('-MF', '-MQ', '-MT', '-MJ'):
            next(args)
        elif arg not in ('-MD', '-MMD', '-MP') and (not arg.startswith('-W') or arg.startswith('-Wno-')):
            cmd.append(arg)
    require('--target=arm64-apple-ios17.0' in ' '.join(cmd), 'unexpected compile record')
    cmd.extend(('-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                '-Wno-unnecessary-virtual-specifier', '-Wno-c99-designator',
                '-Wno-reorder-init-list', '-Wno-deprecated-enum-enum-conversion',
                '-Wno-missing-designated-field-initializers', '-I', str(objdir)))
    call(obj.stem, cmd, record['directory'])


def compile_c(record, src, obj, incdirs, call):
    args = iter(record['arguments'])
    cmd = []
    for arg in args:
        if arg == record['file']:
            cmd.append(str(src))
        elif arg == '-o':
            next(args)
            cmd.extend(('-o', str(obj)))
        elif arg in ('-MF', '-MQ', '-MT', '-MJ'):
            next(args)
        elif arg == '-xc++':
            cmd.append('-xc')
        elif arg.startswith(('-std=c++', '-fno-rtti', '-fno-exceptions', '-stdlib=', '-fapple-kext')):
            continue
        elif arg not in ('-MD', '-MMD', '-MP') and (not arg.startswith('-W') or arg.startswith('-Wno-')):
            cmd.append(arg)
    cmd.extend(('-std=c11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter'))
    for inc in incdirs:
        cmd.extend(('-I', str(inc)))
    call(obj.stem, cmd, record['directory'])


# ---- firmware blob headers (enuma write_*_blob_header) ----

def write_fw_blob_header(fw_path, out_path):
    data = fw_path.read_bytes()
    require(len(data) >= 0x40, f'invalid Novatek firmware blob: {fw_path}')
    lines = ['// Generated at build time; do not commit.',
             '#pragma once', '#include <stdint.h>',
             f'static const uint8_t g_nvt36523_fw_blob[{len(data)}] = {{']
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        lines.append('    ' + ', '.join(f'0x{b:02x}' for b in chunk) + ',')
    lines.append('};')
    out_path.write_text('\n'.join(lines) + '\n')


def write_a650_fw_blobs_header(adreno_dirs, out_path):
    if isinstance(adreno_dirs, (str, Path)):
        adreno_dirs = [Path(adreno_dirs)]
    blobs = (('g_a650_gmu_fw', 'a650_gmu.bin'),
             ('g_a650_sqe_fw', 'a650_sqe.fw'),
             ('g_a650_zap_fw', 'a650_zap.elf'))
    lines = ['// Generated at build time from local firmware cache; do not commit.',
             '#pragma once', '#include <stdint.h>']
    hashes, missing = {}, []
    for sym, name in blobs:
        fw_path = None
        for d in adreno_dirs:
            cand = Path(d) / name
            if cand.is_file() and cand.stat().st_size >= 0x40:
                fw_path = cand
                break
        if fw_path is not None:
            data = fw_path.read_bytes()
            require(len(data) >= 0x40, f'invalid Adreno firmware blob: {fw_path}')
            hashes[name] = sha(fw_path)
        else:
            missing.append(name)
            data = b'\0' * 0x40
            hashes[name] = None
        lines.append(f'static const uint8_t {sym}[{len(data)}] = {{')
        for i in range(0, len(data), 16):
            chunk = data[i:i + 16]
            lines.append('    ' + ', '.join(f'0x{b:02x}' for b in chunk) + ',')
        lines.append('};')
    out_path.write_text('\n'.join(lines) + '\n')
    return hashes, missing


def abi_header():
    text = '''// Generated from the qualified 21H461 IOHIDDevice. No private field access.
#pragma once
#include <IOKit/IOService.h>
#include <IOKit/IOMemoryDescriptor.h>
class IOHIDDevice : public IOService {
 OSDeclareAbstractStructors(IOHIDDevice)
 unsigned char originalPrivate[0xd0-sizeof(IOService)];
public:
 using IOService::setProperty;
 IOReturn Dispatch(IORPC) override;
 void free() override;
 bool init(OSDictionary *properties=nullptr) override;
 bool setProperty(const OSSymbol *, OSObject *) override;
 bool willTerminate(IOService *, IOOptionBits) override;
 IOReturn configureReport(IOReportChannelList *, IOReportConfigureAction, void *, void *) override;
 IOReturn updateReport(IOReportChannelList *, IOReportUpdateAction, void *, void *) override;
 bool start(IOService *) override;
 void stop(IOService *) override;
 bool handleOpen(IOService *, IOOptionBits, void *) override;
 void handleClose(IOService *, IOOptionBits) override;
 bool handleIsOpen(const IOService *) const override;
 bool matchPropertyTable(OSDictionary *, SInt32 *) override;
 IOReturn message(UInt32, IOService *, void *) override;
 IOReturn newUserClient(task_t, void *, UInt32, OSDictionary *, IOUserClient **) override;
'''
    named = {171: 'OSString *newTransportString() const', 173: 'OSString *newProductString() const',
             180: 'IOReturn newReportDescriptor(IOMemoryDescriptor **) const = 0',
             181: 'IOReturn handleReport(IOMemoryDescriptor *, unsigned, IOOptionBits)'}
    for slot in range(168, 207):
        declaration = named.get(slot) or f'__attribute__((deprecated("Unqualified ABI"))) void opaque{slot}()'
        text += f' virtual {declaration};\n'
    text += '};\nstatic_assert(sizeof(IOHIDDevice) == 0xd0, "Original instance size");\n'
    return text


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tree', type=Path, default=ROOT)
    parser.add_argument('--reference', type=Path,
                        default=os.environ.get('UNIXNU_ELISH_ENUMA_DRIVERS_REFERENCE'))
    parser.add_argument('--out', type=Path)
    args = parser.parse_args()
    if os.environ.get('UNIXNU_ELISH_ENUMA_DRIVERS') != '1':
        return
    require(args.reference, 'Set UNIXNU_ELISH_ENUMA_DRIVERS_REFERENCE to the pass-1 kernel.macho')
    tree = args.tree.resolve()
    reference = args.reference.resolve()
    out = (args.out or tree / 'build/elish-enuma-drivers').resolve()
    (out / 'logs').mkdir(parents=True, exist_ok=True)
    objdir = out / 'objects'
    objdir.mkdir(exist_ok=True)

    sys.path[:0] = [str(tree / 'kits/XnuPrelink'), str(tree / 'scripts')]
    from native_prelink import backed_offset as _bo  # noqa: F401  (records tree availability)

    record_path = tree / RECORD
    require(record_path.is_file(), f'missing compile record: {record_path}')
    record = json.loads(record_path.read_text().strip().rstrip(','))

    plan = json.loads(reference.with_name('kernel.json').read_text())
    donor = check_donor(reference, plan)

    def call(tag, argv, cwd):
        run(tag, argv, cwd, out)

    # ---- stage headers (real-bindings build_hid staging) ----
    pkg = DEVICE / 'package'
    touch_dir, power_dir = pkg / 'touch', pkg / 'power'
    wifi_dir, audio_dir, gpu_dir = pkg / 'wifi', pkg / 'audio', pkg / 'gpu'
    geni_dir = tree / 'drivers/QcomGeniSpi'
    adreno_drv_dir = tree / 'drivers/Adreno740'
    adreno_fw_dir = tree / 'kits/AdrenoFirmware'
    adreno_pm4_dir = tree / 'kits/AdrenoPM4'
    arm_smmu_dir = tree / 'kits/ArmSmmu4K'
    sm8250_gpu_dir = DEVICE / 'kits/Sm8250Platform'
    for path in (geni_dir / 'GeniSpi.h', geni_dir / 'GeniSpi.c',
                 adreno_pm4_dir / 'AdrenoPM4.h', adreno_pm4_dir / 'AdrenoPM4.c',
                 sm8250_gpu_dir / 'A650Gmu.h'):
        require(path.is_file(), f'missing dependency: {path}')

    shutil.copyfile(geni_dir / 'GeniSpi.h', objdir / 'GeniSpi.h')
    shutil.copyfile(touch_dir / 'Nvt36523.h', objdir / 'Nvt36523.h')
    shutil.copyfile(power_dir / 'ElishGeniI2c.h', objdir / 'ElishGeniI2c.h')
    (objdir / 'OriginalHidDeviceABI.h').write_text(abi_header())

    fw_novatek = DEVICE / '.cache/firmware/novatek/novatek_nt36523_k81_fw01.bin'
    if fw_novatek.is_file():
        write_fw_blob_header(fw_novatek, objdir / 'nvt36523_fw_blob.h')
    else:
        prebuilt = touch_dir / 'nvt36523_fw_blob.h'
        require(prebuilt.is_file(), f'missing touch firmware: {fw_novatek}')
        shutil.copyfile(prebuilt, objdir / 'nvt36523_fw_blob.h')
        print('note: using pregenerated nvt36523_fw_blob.h', flush=True)

    fw_adreno_dirs = [DEVICE / '.cache/firmware/adreno', pkg / 'firmware/adreno']
    gpu_hashes, gpu_missing = write_a650_fw_blobs_header(fw_adreno_dirs, objdir / 'a650_fw_blobs.h')
    if gpu_missing:
        print(f'WARNING: Adreno firmware missing {gpu_missing}; GPU will not start '
              f'(place blobs in {DEVICE / ".cache/firmware/adreno"} or '
              f'{pkg / "firmware/adreno"} and rebuild)', flush=True)

    for hdr in ('A650Gmu.h', 'A650GmuPower.h', 'A650GmuRegions.h'):
        shutil.copyfile(sm8250_gpu_dir / hdr, objdir / hdr)
    for hdr in ('AdrenoFirmware.h', 'AdrenoHfi.h', 'AdrenoHfiStartup.h', 'AdrenoHfiVotes.h'):
        shutil.copyfile(adreno_fw_dir / hdr, objdir / hdr)
    shutil.copyfile(adreno_pm4_dir / 'AdrenoPM4.h', objdir / 'AdrenoPM4.h')
    for hdr in arm_smmu_dir.glob('ArmSmmu4K*.h'):
        shutil.copyfile(hdr, objdir / hdr.name)
    for hdr in list(adreno_drv_dir.glob('*.h')) + list(adreno_drv_dir.glob('*.inc')):
        shutil.copyfile(hdr, objdir / hdr.name)

    # ---- HID input (deferred metaclass init + audited bindings) ----
    source = out / 'NativeHidInput.cpp'
    shutil.copyfile(touch_dir / 'NativeHidInput.cpp', source)
    hid_obj = objdir / 'NativeHidInput.o'
    compile_cxx(record, source, hid_obj, objdir, call)
    bindings, table, owned = check_object(hid_obj.read_bytes(), donor)
    asm = objdir / 'original-bindings.S'
    asm.write_text(''.join(f'.globl {name}\n.set {name}, {value:#x}\n'
                           for name, value in sorted(bindings.items())))
    binding_obj = objdir / 'original-bindings.o'
    call('bindings', [record['arguments'][0], '--target=arm64-apple-ios17.0', '-c',
                      asm, '-o', binding_obj], out)
    late = objdir / 'NativeHidInput.late.o'
    call('late', ['llvm-objcopy', '--remove-section=__DATA,__mod_init_func', hid_obj, late], out)
    late_init(late)
    require(check_object(late.read_bytes(), donor) == (bindings, table, owned), 'late HID ABI changed')

    # ---- real input + platform drivers ----
    cxx_sources = [
        (touch_dir / 'ElishHidBootstrap.cpp', objdir / 'ElishHidBootstrap.o', None),
        (touch_dir / 'ElishTouchDriver.cpp', objdir / 'ElishTouchDriver.o', None),
        (touch_dir / 'ElishButtonsDriver.cpp', objdir / 'ElishButtonsDriver.o', None),
        (power_dir / 'ElishBacklight.cpp', objdir / 'ElishBacklight.o', None),
        (power_dir / 'ElishBattery.cpp', objdir / 'ElishBattery.o', None),
        (wifi_dir / 'ElishWifiDriver.cpp', objdir / 'ElishWifiDriver.o', None),
        (audio_dir / 'ElishAudioDriver.cpp', objdir / 'ElishAudioDriver.o', None),
        (gpu_dir / 'ElishGpuStage1.cpp', objdir / 'ElishGpuStage1.o', None),
        (gpu_dir / 'ElishGpuAccelerator.cpp', objdir / 'ElishGpuAccelerator.o', None),
    ]
    a6xx_overrides = ('NativeAdrenoRing.cpp', 'NativeAdrenoIrq.cpp',
                      'NativeAdrenoCpInit.cpp', 'NativeAdrenoSmmuContext.cpp')
    for name in a6xx_overrides:
        cxx_sources.append((gpu_dir / name, objdir / (Path(name).stem + '.o'), None))
    adreno_common = ('NativeAdrenoPublish.cpp', 'NativeAdrenoUserClient.cpp',
                     'NativeAdrenoVm.cpp', 'NativeAdrenoSubmit.cpp',
                     'NativeAdrenoMemory.cpp', 'NativeAdrenoSmmuMemory.cpp',
                     'NativeAdrenoGpuContext.cpp', 'NativeAdrenoTimer.cpp',
                     'NativeAdrenoSha256.cpp', 'NativeAdrenoBoard.cpp',
                     'NativeAdrenoCpu.cpp', 'NativeAdrenoClient.cpp',
                     'NativeAdrenoPreempt.cpp')
    adreno_record = dict(record)
    adreno_record['arguments'] = list(record['arguments']) + [
        '-Dtask_get_gpu_role(t)=0',
        '-DPRIO_DARWIN_GPU_BACKGROUND=1',
        '-DPRIO_DARWIN_GPU_UTILITY=2',
    ]
    for name in adreno_common:
        cxx_sources.append((adreno_drv_dir / name, objdir / (Path(name).stem + '.o'), adreno_record))
    for src, obj, rec in cxx_sources:
        require(src.is_file(), f'missing source: {src}')
        compile_cxx(rec or record, src, obj, objdir, call)

    # accelerator: drop static initializer from early load and globalize it
    accel_obj = objdir / 'NativeAdrenoAccelerator.o'
    require((adreno_drv_dir / 'NativeAdrenoAccelerator.cpp').is_file(), 'missing NativeAdrenoAccelerator.cpp')
    compile_cxx(record, adreno_drv_dir / 'NativeAdrenoAccelerator.cpp', accel_obj, objdir, call)
    accel_late = objdir / 'NativeAdrenoAccelerator.late.o'
    call('accel-late', ['llvm-objcopy', '--remove-section=__DATA,__mod_init_func',
                        accel_obj, accel_late], out)
    late_globalize(accel_late, ACCEL_INITIALIZER)

    adreno_asm = objdir / 'adreno-bindings.S'
    adreno_asm.write_text(''.join(f'.globl {name}\n.set {name}, {value:#x}\n'
                                  for name, value in sorted(ADRENO_BINDINGS.items())))
    adreno_binding = objdir / 'adreno-bindings.o'
    call('adreno-bindings', [record['arguments'][0], '--target=arm64-apple-ios17.0', '-c',
                             adreno_asm, '-o', adreno_binding], out)

    # ---- C drivers ----
    c_sources = [
        (touch_dir / 'Nvt36523.c', objdir / 'Nvt36523.o'),
        (geni_dir / 'GeniSpi.c', objdir / 'GeniSpi.o'),
        (power_dir / 'ElishGeniI2c.c', objdir / 'ElishGeniI2c.o'),
        (wifi_dir / 'Sm8250Pcie.c', objdir / 'Sm8250Pcie.o'),
        (wifi_dir / 'Qca6390Wifi.c', objdir / 'Qca6390Wifi.o'),
        (audio_dir / 'Cs35l41Amp.c', objdir / 'Cs35l41Amp.o'),
        (audio_dir / 'Sm8250LpassAudio.c', objdir / 'Sm8250LpassAudio.o'),
    ]
    for name in ('A650Gmu', 'A650GmuPower', 'A650GmuRegions'):
        c_sources.append((sm8250_gpu_dir / (name + '.c'), objdir / (name + '.o')))
    for name in ('AdrenoFirmware', 'AdrenoHfi', 'AdrenoHfiStartup', 'AdrenoHfiVotes'):
        c_sources.append((adreno_fw_dir / (name + '.c'), objdir / (name + '.o')))
    c_sources.append((adreno_pm4_dir / 'AdrenoPM4.c', objdir / 'AdrenoPM4.o'))
    for name in ('ArmSmmu4K', 'ArmSmmu4KAudit', 'ArmSmmu4KContext', 'ArmSmmu4KLive',
                 'ArmSmmu4KMmio', 'ArmSmmu4KProgram', 'ArmSmmu4KStreams', 'ArmSmmu4KTableMemory'):
        c_sources.append((arm_smmu_dir / (name + '.c'), objdir / (name + '.o')))
    for src, obj in c_sources:
        require(src.is_file(), f'missing source: {src}')
        compile_c(record, src, obj, (objdir,), call)

    # ---- archive ----
    archive = out / 'libElishEnumaDrivers.a'
    pending = out / 'libElishEnumaDrivers.tmp.a'
    pending.unlink(missing_ok=True)
    members = [late, binding_obj, accel_late, adreno_binding]
    members += [obj for _, obj, _ in cxx_sources]
    members += [obj for _, obj in c_sources]
    for member in members:
        require(member.is_file(), f'missing object: {member}')
    call('archive', ['llvm-ar', 'rcsD', pending, *members], out)
    pending.replace(archive)

    report = {
        'source_revision': HID_REVISION,
        'archive': archive.name,
        'archive_sha256': sha(archive.read_bytes()),
        'members': [m.name for m in members],
        'hid_bindings': {name: hex(value) for name, value in bindings.items()},
        'hid_slots': table,
        'hid_owned': owned,
        'adreno_bindings': {name: hex(value) for name, value in ADRENO_BINDINGS.items()},
        'gpu_firmware_sha256': gpu_hashes,
        'gpu_firmware_missing': gpu_missing,
        'reference_candidate_sha256': plan['candidate_sha256'],
    }
    (out / 'result.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f"PASS: libElishEnumaDrivers.a ({report['archive_sha256'][:12]}), "
          f"{len(members)} objects, GPU fw missing={gpu_missing or 'none'}")


if __name__ == '__main__':
    main()

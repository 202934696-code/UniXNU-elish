#!/usr/bin/env bash
# Isolated full-system build for elish using the public crystalWinter666 format2 source.
# Usage: ci-full.sh probe|prepare|build
set -euo pipefail

MODE="${1:-probe}"
ROOT="${GITHUB_WORKSPACE:-$PWD}"
DEVICE="${DEVICE_DIR:-$ROOT/device}"
CORE="${CORE_DIR:-$ROOT/UniXNU}"
UEFI="${UEFI_DIR:-$ROOT/uefi-elish}"
PROFILE="ipados-17.7.11-21H461"
CONFIG_NAME="elish_full"
INPUTS="$CORE/out/elish-full-inputs"
IPSW_CACHE="$CORE/out/ipsw/21H461"

export UNIXNU_UNIQUE_CHIP_ID="${UNIXNU_UNIQUE_CHIP_ID:-958bdc0f}"
export UNIXNU_UEFI="$UEFI"
export UNIXNU_ELISH_TOUCH_STOCK_BOOT="${UNIXNU_ELISH_TOUCH_STOCK_BOOT:-}"
export JOBS="${JOBS:-$(sysctl -n hw.ncpu 2>/dev/null || echo 4)}"
PYTHON_BIN="$(command -v python3)"

echo "== mode=$MODE device=$DEVICE core=$CORE uefi=$UEFI jobs=$JOBS =="
df -h /

git -C "$CORE" apply "$DEVICE/patches/unixnu-build-support.patch"

brew install dtc llvm lld cmake mtools blacktop/tap/ipsw

if [[ "$MODE" == "probe" ]]; then
  cd "$DEVICE"
  ./scripts/package.sh --check --os "$PROFILE"
  df -h /
  exit 0
fi

mkdir -p "$INPUTS"

# Fetch pinned git feeds, small IPSW components, and verify the patch series.
cd "$DEVICE"
./scripts/package.sh --check --os "$PROFILE"
python3 "$CORE/unixnu" ipsw fetch -D "$DEVICE" --os "$PROFILE" OS "Cryptex1,SystemOS"
df -h /

OS_DMG="$IPSW_CACHE/044-76040-038.dmg"
SYS_DMG="$IPSW_CACHE/044-76034-038.dmg"
STATIC_TC="$IPSW_CACHE/044-76040-038.dmg.trustcache"
SYSTEM_TC="$IPSW_CACHE/044-76034-038.dmg.trustcache"
for f in "$OS_DMG" "$SYS_DMG" "$STATIC_TC" "$SYSTEM_TC"; do
  test -f "$f" || { echo "missing IPSW input: $f" >&2; exit 1; }
done

# Build the first-install 1 GiB APFS Data seed while the OS DMG is attached.
rm -f "$INPUTS/data-seed.dbr" "$INPUTS/data-seed.json"
sudo -E "$PYTHON_BIN" "$DEVICE/scripts/ci-make-data-seed.py" "$OS_DMG" "$INPUTS/data-seed.dbr" \
  --core "$CORE" --device "$DEVICE" --gib 1 | tee "$INPUTS/data-seed.log"
DATA_UUID=$(sed -n 's/^DATA_SEED_UUID=//p' "$INPUTS/data-seed.log" | tail -1)
test -n "$DATA_UUID" || { echo "Data seed UUID was not produced" >&2; exit 1; }
echo "Data UUID: $DATA_UUID"

# Build the RootPolicies digest bundle directly from the two raw disks.
rm -rf "$INPUTS/root-digests"
sudo -E "$PYTHON_BIN" "$DEVICE/scripts/ci-make-root-digests.py" "$OS_DMG" "$SYS_DMG" "$INPUTS/root-digests"
test -f "$INPUTS/root-digests/elish-root-digests.bin"

# Build the unchanged original Static+System trust bundle.
python3 "$DEVICE/scripts/ci-make-trust-bundle.py" "$STATIC_TC" "$SYSTEM_TC" "$INPUTS/trust.bundle"

# The two DMGs are no longer needed; keep the small derived inputs.
rm -f "$OS_DMG" "$SYS_DMG" "$OS_DMG.partial" "$SYS_DMG.partial"
df -h /

if [[ "$MODE" == "prepare" ]]; then
  exit 0
fi

# Refresh the active configuration and bind the Data seed UUID into the kernel.
python3 "$CORE/unixnu" defconfig elish_full_defconfig -D "$DEVICE" --os "$PROFILE"
ACTIVE_CONFIG="$CORE/out/elish/$PROFILE/$CONFIG_NAME/.config"
test -f "$ACTIVE_CONFIG" || { echo "missing active config: $ACTIVE_CONFIG" >&2; exit 1; }
python3 - "$ACTIVE_CONFIG" "$DATA_UUID" <<'PY'
import re, sys
from pathlib import Path
path, uuid = Path(sys.argv[1]), sys.argv[2]
text = path.read_text()
text, count = re.subn(r'^CONFIG_XNU_OWNER_DATA_VOLUME_UUID=.*$',
                      f'CONFIG_XNU_OWNER_DATA_VOLUME_UUID="{uuid}"', text, flags=re.M)
if count != 1:
    raise SystemExit(f'expected one CONFIG_XNU_OWNER_DATA_VOLUME_UUID line, found {count}')
path.write_text(text)
print(f'bound CONFIG_XNU_OWNER_DATA_VOLUME_UUID={uuid}')
PY

# Pass 1: build the reference kernel with legacy display disabled and without HID.
# The display and HID archive builders audit this prelinked kernel before they can build.
python3 - "$ACTIVE_CONFIG" <<'PY'
import sys
from pathlib import Path
path = Path(sys.argv[1])
text = path.read_text()
text, count = __import__('re').subn(r'^CONFIG_XNU_NATIVE_LEGACY_DISPLAY=.*$',
                                    'CONFIG_XNU_NATIVE_LEGACY_DISPLAY=n', text, flags=__import__('re').M)
if count != 1:
    raise SystemExit('missing CONFIG_XNU_NATIVE_LEGACY_DISPLAY')
path.write_text(text)
PY
UNIXNU_ELISH_ROOT_DIGESTS="$INPUTS/root-digests/elish-root-digests.bin" \
  python3 "$CORE/unixnu" build kernel -D "$DEVICE" --os "$PROFILE" -j "$JOBS"
test -f "$CORE/out/elish/$PROFILE/$CONFIG_NAME/kernel/kernel.macho"

# Save pass-1 kernel + json as the HID reference (pass-2 overwrites the same path).
HID_REF_DIR="$INPUTS/hid-ref"
mkdir -p "$HID_REF_DIR"
cp "$CORE/out/elish/$PROFILE/$CONFIG_NAME/kernel/kernel.macho" "$HID_REF_DIR/kernel.macho"
cp "$CORE/out/elish/$PROFILE/$CONFIG_NAME/kernel/kernel.json" "$HID_REF_DIR/kernel.json"
echo "HID reference saved: $(sha256sum "$HID_REF_DIR/kernel.macho")"

# Pass 2: enable legacy display + the enuma driver suite and rebuild against the reference kernel.
python3 - "$ACTIVE_CONFIG" <<'PY'
import re, sys
from pathlib import Path
path = Path(sys.argv[1])
text = path.read_text()
text, count = re.subn(r'^CONFIG_XNU_NATIVE_LEGACY_DISPLAY=.*$',
                      'CONFIG_XNU_NATIVE_LEGACY_DISPLAY=y', text, flags=re.M)
if count != 1:
    raise SystemExit('missing CONFIG_XNU_NATIVE_LEGACY_DISPLAY')
# Drop the pass-1 legacy touch archive and force-load the enuma driver suite instead.
text, count = re.subn(r'^(CONFIG_XNU_EXTRA_LD_ARCHIVES=".*?) ?\{tree\}/build/elish-touch/libElishTouch\.a(")$',
                      r'\1\2', text, flags=re.M)
if count != 1:
    raise SystemExit('missing CONFIG_XNU_EXTRA_LD_ARCHIVES libElishTouch.a entry')
text, count = re.subn(r'^(CONFIG_XNU_EXTRA_LD_ARCHIVES=".*?)"$',
                      r'\1 -Wl,-force_load,{tree}/build/elish-enuma-drivers/libElishEnumaDrivers.a"',
                      text, flags=re.M)
if count != 1:
    raise SystemExit('missing CONFIG_XNU_EXTRA_LD_ARCHIVES')
path.write_text(text)
print('enabled CONFIG_XNU_NATIVE_LEGACY_DISPLAY=y and libElishEnumaDrivers.a')
PY
export UNIXNU_ELISH_ENUMA_DRIVERS=1
export UNIXNU_ELISH_ENUMA_DRIVERS_REFERENCE="$HID_REF_DIR/kernel.macho"
UNIXNU_ELISH_ROOT_DIGESTS="$INPUTS/root-digests/elish-root-digests.bin" \
  python3 "$CORE/unixnu" build kernel -D "$DEVICE" --os "$PROFILE" -j "$JOBS"

# Payload: verified UFS root policies, original trust cache, 1 GiB RAM Data seed.
python3 "$CORE/unixnu" build payload -D "$DEVICE" --os "$PROFILE" --uefi "$UEFI" \
  --data-ramdisk "$INPUTS/data-seed.dbr" \
  --root-policies "$INPUTS/root-digests/elish-root-digests.bin" \
  --trust-cache "$INPUTS/trust.bundle" \
  --unique-chip-id "$UNIXNU_UNIQUE_CHIP_ID"

# Firmware and boot image.
python3 "$CORE/unixnu" build firmware -D "$DEVICE" --os "$PROFILE" --uefi "$UEFI"
python3 "$CORE/unixnu" bootimg -D "$DEVICE" --os "$PROFILE" --uefi "$UEFI"

WORK="$CORE/out/elish/$PROFILE/$CONFIG_NAME"
test -f "$WORK/boot/boot.img"
cp "$WORK/boot/boot.img" "$INPUTS/boot-full.img"
cp "$WORK/payload/payload.img" "$INPUTS/payload-full.img"
cp "$WORK/kernel/kernel.macho" "$INPUTS/kernel-full.macho"
python3 - "$INPUTS/boot-full.img" "$INPUTS/payload-full.img" "$INPUTS/kernel-full.macho" <<'PY'
import hashlib, json, sys
from pathlib import Path
for name in sys.argv[1:]:
    p = Path(name)
    print(f'{p.name}: {p.stat().st_size} bytes sha256 {hashlib.sha256(p.read_bytes()).hexdigest()}')
PY
df -h /

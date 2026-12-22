"""Build a normal-boot image: patched diag08 FD (UFS SMMU routes retained) plus
the probe4 kernel/ADT payload, with unixnu.toml args minus the UFS probe/root flags."""
import os, sys
from pathlib import Path
ROOT = Path(r"C:/Users/CPB/WorkBuddy/2026-12-17-20-09-15/线上项目")
os.environ["UNIXNU_NEW_PAYLOAD"] = str(ROOT / "out/elish-full-probe4/build/payload-full.img")
os.environ["UNIXNU_PROBE_OUT"] = os.environ.get("UNIXNU_PROBE_OUT", str(ROOT / "out/elish-stage6-normal"))
sys.path.insert(0, str(ROOT / "_worktmp"))
import warnings; warnings.filterwarnings("ignore")
import rebuild_diag08_ufs as r

_orig_init = r.PyFatFS.__init__
_orig_read = r.PyFatFS.readbytes

def _init(self, *a, **k):
    _orig_init(self, *a, **k)
    self._img = a[0] if a else None

def _read(self, path, *a, **k):
    data = _orig_read(self, path, *a, **k)
    if path == "/EFI/UniXNU/unixnu.toml" and str(self._img) == os.environ["UNIXNU_NEW_PAYLOAD"]:
        text = data.decode()
        keep_root = os.environ.get("UNIXNU_KEEP_UFS_ROOT") == "1"
        old, new = (" elish-ufs-probe=1", "") if keep_root else (" elish-ufs-root=1 elish-ufs-probe=1", "")
        if old not in text:
            raise SystemExit("probe args not found in toml")
        data = text.replace(old, new).encode()
        extra = os.environ.get("UNIXNU_EXTRA_ARGS", "").strip()
        if extra:
            if data.count(b'elish-touch=1"') != 1:
                raise SystemExit("args line not found in toml")
            data = data.replace(b'elish-touch=1"', ("elish-touch=1 " + extra + '"').encode())
    return data

r.PyFatFS.__init__ = _init
r.PyFatFS.readbytes = _read
r.main()

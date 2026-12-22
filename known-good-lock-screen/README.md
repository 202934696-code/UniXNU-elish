# elish 已知可进锁屏基线（known-good lock-screen baseline）

本目录保存小米平板 5 Pro Wi-Fi（elish / SM8250-AC，6GB/128GB）**真机已验证可进 iPadOS 17.7.11 锁屏**的完整内核与补丁组合。它是一份**对照基线**，用于与新 enuma 驱动套件构建做二分排错；不参与 `ci-full.sh` 的默认构建流程。

## 基线组合

| 组件 | 文件 / 来源 | SHA-256 |
|---|---|---|
| 可进锁屏内核 | `kernel.macho`（Release asset） | `899e353dd892686f533499d46b8445af1537b69aeb5257e6d0002e0e064f7a4d` |
| 内核二进制补丁 | `patch_brk_ring.py` | `3dfeeb938486d5bd3bfefff7b20417f1cc8d03239bdfcecda0380853b3e7d233` |
| 已验证 UEFI FD | `fd-diag08.bin` | `32536f290f4789c21dff410aa7fff4f898e492440fcac094694ff3725f12626b` |
| ADT | `kernel.cluster.adt` | `708cb04044f81a8592ea5277cd1f64e5c400e3ef9dd561853023c1af6bfc6b7b` |
| TrustCache | `trust.bundle` | `7416ca4f8377146626bb284e2133c76bee6cb4e3ee0af5d648b186235a7323a7` |
| 启动参数 | `unixnu.toml` | `c80d527d290b9d1939e0c029a8ee7f196483c3f8c3e602eea44bd87b7c0ab6f6` |
| 完整 boot.img | `boot-gop-clean-noramonly.img`（Release asset） | `fa88a3ba47a522ced708c4ff8bd09099eeb31c74aa9895b6007a4fe146d706f7` |

二进制下载（GitHub Release `known-good-lock-screen`）：
- `kernel.macho`：https://github.com/202934696-code/UniXNU-elish/releases/download/known-good-lock-screen/kernel.macho
- `boot-gop-clean-noramonly.img`：https://github.com/202934696-code/UniXNU-elish/releases/download/known-good-lock-screen/boot-gop-clean-noramonly.img

`kernel.macho` 由 CI probe4 内核 `a4d02ffb6e0b172d9303c4fc756c38c9717ac57cd908117561520dda194e92d8` 施加 `patch_brk_ring.py` 得到；该补丁是 SpringBoard BRK 诊断环形缓冲，**硬编码 VA**（`HOLE=0xfffffff007a3bcc4`、`SCR=0xfffffff007b7e000` 等），只能用于这一版段布局，不能直接套到段布局后移 0x88000 的 enuma 新内核。

## 为什么这些补丁不在 CI 里

`crystal-full` 的 `ci-full.sh` / `board.toml` 从未包含 boot 组装层的修补；此前能进锁屏靠的是本地脚本：

- `rebuild_diag08_ufs.py`：保留 diag08 已验证的 BootShim + FD，只替换 UNXNFAT1 ramdisk 内的 FAT payload；`ramdisk_compression = "uefi-chunks"` 是让新构建产出 UNXNFAT1 的开关。
- `build_normal_boot.py`：从 payload 的 `unixnu.toml` 去掉 `elish-ufs-probe=1`，注入 GOP 显示门控参数组。
- `patch_fd_retain_ufs.py`：给 FD 打 retain-UFS 补丁。
- `build_gop_hid.py`：从 CI `kernel-full.macho` 组装 `boot-gop-enuma-retainufs.img` 的入口。

## 已知良好的 kernel_args

```
-v serial=3 debug=0x14e kt_fixed_zones=120 armcpu-diagnostics=1 -no_slto_panic
ml-timeout-lock-panic-scale=40 elish-ufs-root=1 elish-aks=1 elish-touch=1
smp=1 offline-mobile-graphics-load=1 offline-legacy-phase=4 offline-legacy-register=1
offline-legacy-pm=1 offline-legacy-gop=1 offline-legacy-transfer=1
offline-legacy-retire=1 offline-legacy-validate=1
```

无 `elish-ufs-probe=1`，无 `elish-ram-only=420`，无 180s 快照 panic。

## 硬件参数注意

真机为 **6GB RAM (`dram_size = 0x180000000`)**，而当前 `board.toml` 仍为 8GB `0x200000000`（沿用 enuma 的配置）。做新内核二分时请先修正此项并优先使用本目录的旧 ADT 作为对照。

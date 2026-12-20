// SPDX-License-Identifier: BSD-3-Clause
// Volatile RAM-root store backend and static-link stubs for optional weak_import hooks
// in RamBlock and ArmCpu when UFS/PMGR/Display/GPU are disabled (Stage 6 RAM-root).
#include <stddef.h>
#include <stdint.h>

extern "C" {
struct NativeUfsStoreRun;

// RamBlock optional persistent-store hooks (mode=0 -> volatile RAM-root only).
unsigned native_ufs_store_mode(void) { return 0; }
int native_ufs_store_open(uint64_t, uint64_t *, const char **why) {
    if (why) *why = "elish RAM root has no persistent store";
    return 0;
}
int native_ufs_store_read(uint64_t, uint32_t, void *) { return 0; }
int native_ufs_store_readv(const NativeUfsStoreRun *, uint32_t) { return 0; }
int native_ufs_store_write(uint64_t, uint32_t, const void *) { return 0; }
int native_ufs_store_write_cached(uint64_t, uint32_t, const void *) { return 0; }
int native_ufs_store_sync(void) { return 0; }
unsigned native_ufs_store_gpt_check(void) { return 0; }

// RamBlock optional loader-memory release hook (from macOS 27 payload-addon-release.patch).
bool ml_static_mfree_prepare(uintptr_t, size_t) { return false; }

// ArmCpu optional platform-sleep / PSCI-idle / Display / PMGR / GPU hooks.
void (*arm64_platform_sleep_hook)(int) = nullptr;
int (*arm64_platform_idle_enter_hook)(void *, int, int (*)(void)) = nullptr;
void (*arm64_platform_idle_resume_hook)(void *) = nullptr;
volatile uint32_t native_legacy_panel_off = 0;
volatile uint32_t native_external_display_active = 0;
volatile uint32_t sheng_system_sleeping = 0;
bool sheng_sched_has_active_gpu_render(void) { return false; }
}

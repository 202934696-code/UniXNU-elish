// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adreno A650 Stage 2 kernel bridge for enuma (Xiaomi Pad 5 Pro 5G, SM8250-AC):
// loads IOGPUFamily, runs the late-globalized AGXAccelerator static initializer
// (subclassing original IOAcceleratorES), and publishes AGXAccelerator with
// MetalPluginName and NativeSandboxGrantProcess properties.
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <stdint.h>

extern kmod_info_t g_kernel_kmod_info;
extern "C" kern_return_t OSKextLoadKextWithIdentifier(const char *);
extern "C" void elish_adreno_accelerator_static_init(void)
    __asm__("__GLOBAL__sub_I_NativeAdrenoAccelerator.cpp");
extern "C" IOService *native_adreno_accelerator_allocate(void);
extern "C" unsigned native_adreno_accelerator_instance_size(void);

extern "C" volatile uint32_t native_gpu_dcvs[15] = {0};
extern "C" volatile uint32_t native_adreno_submit_phase[8] = {0};

extern "C" unsigned int native_pmap_user_mappings(
    ppnum_t pn, void **pmaps, uint64_t *vas, char *names)
{
    (void)pn;
    (void)pmaps;
    (void)vas;
    (void)names;
    return 0u;
}

extern "C" int boot_log_export_put(
    uint32_t generation, uint32_t total, uint32_t offset,
    const void *data, uint32_t size)
{
    (void)generation;
    (void)total;
    (void)offset;
    (void)data;
    (void)size;
    return -1;
}

extern "C" IOReturn native_gop_handoff_call(
    uint32_t op, task_t task, const void *in, size_t inSize,
    void *out, size_t outSize)
{
    (void)op;
    (void)task;
    (void)in;
    (void)inSize;
    (void)out;
    (void)outSize;
    return kIOReturnUnsupported;
}

extern "C" IOMemoryDescriptor *native_gop_handoff_memory(void)
{
    return nullptr;
}

extern "C" void elish_gpu_accelerator_publish(void)
{
    static bool published = false;
    if (published)
        return;

    const kern_return_t kext_rc = OSKextLoadKextWithIdentifier("com.apple.iokit.IOGPUFamily");
    const OSSymbol *base_name = OSSymbol::withCString("IOAcceleratorES");
    const OSMetaClass *base_meta =
        base_name ? OSMetaClass::getMetaClassWithName(base_name) : nullptr;
    const unsigned base_size = base_meta ? base_meta->getClassSize() : 0u;
    OSSafeReleaseNULL(base_name);
    if (base_size != 136u) {
        printf("enuma gpu: IOGPUFamily load=0x%x IOAcceleratorES size=%u (expected 136)\n",
               static_cast<unsigned>(kext_rc), base_size);
        return;
    }

    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        printf("enuma gpu: preModLoad failed for AGXAccelerator\n");
        return;
    }
    elish_adreno_accelerator_static_init();
    const kern_return_t post_rc = OSMetaClass::postModLoad(handle);
    if (post_rc != KERN_SUCCESS) {
        printf("enuma gpu: postModLoad failed for AGXAccelerator: 0x%x\n",
               static_cast<unsigned>(post_rc));
        return;
    }

    IOService *resource = IOService::getResourceService();
    IOService *accel = native_adreno_accelerator_allocate();
    const bool valid = accel && accel->metaCast("IOAcceleratorES") && accel->init();
    const bool attached = valid && resource && accel->attach(resource);
    if (!attached) {
        printf("enuma gpu: AGXAccelerator init=%d attach=%d\n", valid ? 1 : 0, attached ? 1 : 0);
        if (accel)
            accel->release();
        return;
    }

    const bool p_plugin = accel->setProperty("MetalPluginName", "NativeAdrenoMetal");
    const bool p_grant = accel->setProperty(
        "NativeSandboxGrantProcess",
        "backboardd,SpringBoard,RenderBox,com.apple.WebKit.GPU,PosterBoard");
    accel->registerService();
    published = true;
    printf("enuma gpu: AGXAccelerator published size=%u plugin=%d grant=%d\n",
           native_adreno_accelerator_instance_size(), p_plugin ? 1 : 0, p_grant ? 1 : 0);
}

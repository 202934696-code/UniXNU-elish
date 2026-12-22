/* SPDX-License-Identifier: MIT */
/* A6xx override of UniXNU/drivers/Adreno740/NativeAdrenoCpInit.cpp for Adreno A650 (enuma):
 * 8-dword CP_ME_INIT with 0x2f mask, no CP_THREAD_CONTROL, no pwrup list. */
#include "NativeAdrenoCpInit.h"
#include "AdrenoPM4.h"
#include <IOKit/IOLib.h>

enum : uint32_t {
    CpSqeInstrBase = 0x0830,
    CpMeInitOpcode = 0x48,
    CpMeInitWords = 8
};
IOReturn NativeAdrenoCpInit::poison()
{
    poisoned_=true;return kIOReturnIOError;
}
uint32_t NativeAdrenoCpInit::meInitMask()
{
    return 0x0000002fu;
}
IOReturn NativeAdrenoCpInit::run(const NativeAdrenoRingIo *io,NativeAdrenoRing *ring,
    const NativeAdrenoCpInitConfig *config,uint32_t *fence,bool fenced)
{
    if(!fence)return kIOReturnBadArgument;*fence=0;
    if(done_ || poisoned_)return kIOReturnNotReady;
    if(!io || !io->write32 || !ring || ring->poisoned())return kIOReturnBadArgument;
    if(!config || !config->sqe_iova || (config->sqe_iova&4095) ||
        config->sqe_iova>=UINT64_C(1)<<48)
        return kIOReturnBadArgument;
    if(config->sqe_base_programmed) {
        uint32_t lo=0,hi=0;
        if(!io->read32 || io->read32(io->cookie,CpSqeInstrBase,&lo) || io->read32(io->cookie,CpSqeInstrBase+1,&hi) ||
            (((uint64_t)hi<<32)|lo)!=config->sqe_iova)return poison();
    } else if(io->write32(io->cookie,CpSqeInstrBase,(uint32_t)config->sqe_iova) ||
        io->write32(io->cookie,CpSqeInstrBase+1,(uint32_t)(config->sqe_iova>>32)))
        return poison();
    uint32_t words[CpMeInitWords]={0};
    if(AdrenoPM4Type7(CpMeInitOpcode,7,&words[0])!=AdrenoPM4Success)return poison();
    words[1]=meInitMask();
    words[2]=0x00000003u;     /* hardware contexts */
    words[3]=0x20000000u;     /* error detection */
    words[4]=0x00000002u;     /* operation mode */
    words[5]=0u;
    words[6]=0u;
    words[7]=0u;
    uint32_t value=0;
    const IOReturn status=fenced?ring->submit(words,CpMeInitWords,&value):ring->submitUnfenced(words,CpMeInitWords);
    if(status)return poison();
    done_=true;*fence=value;
    return kIOReturnSuccess;
}

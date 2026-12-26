// Entry observer dispatcher: routes the recompiler's observed function entries
// (projects/wsr/recomp.yml, entry_observer) to the sports' hooks.

#include "vr/mkw_vr_instrumentation.h"
#include "vr/wsr_vr_scene.h"
#include "ppc_runtime.h"
#include "memory.h"

#include <cstdio>

extern "C" void MkwVRObserveTranslatedFunctionEntry(uint32_t address,
                                                      const CpuContext* context) noexcept {
    if (context == nullptr) {
        return;
    }
    if (address == 0x801C373Cu) {
        // TEMP (Golf bring-up): log the scene creator's create(id) target. Verified in the
        // generated func_801C373C: r29 = r3 (mgr); creator = *(mgr + 4); create = *(*creator + 8),
        // called indirectly with r4 = id (loc 0x801C3858).
        {
            static int s_creatorLogs = 0;
            const uint32_t mgr = context->gpr[3];
            if (s_creatorLogs < 4 && Memory::Contains(mgr + 4u, 4u)) {
                const uint32_t creator = Memory::Read32(mgr + 4u);
                if (Memory::Contains(creator, 4u)) {
                    const uint32_t vtbl = Memory::Read32(creator);
                    if (Memory::Contains(vtbl + 8u, 4u)) {
                        ++s_creatorLogs;
                        std::fprintf(stderr, "[wsr-vr] scene-creator mgr=0x%08X creator=0x%08X vtbl=0x%08X create=0x%08X id=%d\n",
                                     mgr, creator, vtbl, Memory::Read32(vtbl + 8u),
                                     static_cast<int32_t>(context->gpr[4]));
                    }
                }
            }
        }
        mkw::vr::WsrVRObserveSceneCreate(static_cast<int32_t>(context->gpr[4]));
    } else if (address == 0x8018F6C0u) {
        mkw::vr::WsrVRObserveScnMdlPosture(context->gpr[3], context->gpr[5]);
    } else if (address == 0x805F4290u) {
        mkw::vr::WsrVRObserveSwfFighterCalc(context->gpr[3]);
    } else if (address == 0x80605000u) {
        mkw::vr::WsrVRObserveSwfStagePos(context->gpr[3]);
    } else if (address == 0x80643F08u) {
        mkw::vr::WsrVRObserveModelSetMtx(context->gpr[3], context->gpr[4]);
    } else if (address == 0x80602768u) {
        mkw::vr::WsrVRObserveSwfSwordColUpdate(context->gpr[3]);
    } else if (address == 0x805F2FC8u) {
        mkw::vr::WsrVRObserveSwfFighterHit(context->gpr[3]);
    } else if (address == 0x8061EA1Cu || address == 0x8061EABCu) {
        mkw::vr::WsrVRObserveSpeedSliceGroupDraw(context->gpr[3]);
    } else if (address == 0x803F8558u || address == 0x803F7E48u || address == 0x803F7FB8u) {
        mkw::vr::WsrVRObserveGolfShotState(address, context->gpr[3]);
    } else if (address == 0x8062A0A4u) {
        mkw::vr::WsrVRObserveSwfStandMiiAtlas(context->gpr[3], context->gpr[13]);
    }
}

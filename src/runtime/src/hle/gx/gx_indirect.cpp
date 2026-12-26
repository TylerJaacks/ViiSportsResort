// gx_indirect.cpp - Indirect Texture / Bump Mapping
#include "gx_internal.h"

// ============================================================================
// Indirect Texture Stages
// ============================================================================

static void GX__SetNumIndStages_80038440_gx(uint32_t n) { GXSetNumIndStages((u8)n); }
GX_DEFERRED_OVERRIDE_VOID(80038440, GX__SetNumIndStages_80038440, (uint32_t n), (n));

static void GX__SetIndTexOrder_80038370_gx(uint32_t s, uint32_t c, uint32_t m) {
    GXSetIndTexOrder((GXIndTexStageID)s, (GXTexCoordID)(c==0xFFu?0:c), (GXTexMapID)(m==0xFFu?0:m));
}
GX_DEFERRED_OVERRIDE_VOID(80038370, GX__SetIndTexOrder_80038370, (uint32_t s, uint32_t c, uint32_t m), (s, c, m));

static void GX__SetIndTexCoordScale_80038270_gx(uint32_t s, uint32_t ss, uint32_t ts) {
    GXSetIndTexCoordScale((GXIndTexStageID)s, (GXIndTexScale)ss, (GXIndTexScale)ts);
}
GX_DEFERRED_OVERRIDE_VOID(80038270, GX__SetIndTexCoordScale_80038270, (uint32_t s, uint32_t ss, uint32_t ts), (s, ss, ts));

struct GxIndTexMtxSnapshot {
    float m[6];
};
static void GX__SetIndTexMtx_gx(uint32_t id, GxIndTexMtxSnapshot mtx, uint32_t se) {
    GXSetIndTexMtx((GXIndTexMtxID)id, mtx.m, (s8)se);
}
extern "C" void GX__SetIndTexMtx_80038130(uint32_t id, uint32_t ma, uint32_t se) {
    GxIndTexMtxSnapshot mtx{};
    for(int i=0; i<6; ++i) mtx.m[i]=Memory::ReadFloat32(ma+i*4);
    GxThread::Post(&GX__SetIndTexMtx_gx, id, mtx, se);
}
PPC_NATIVE_OVERRIDE_VOID(80038130, GX__SetIndTexMtx_80038130, (uint32_t id, uint32_t ma, uint32_t se), (id, ma, se));

// ============================================================================
// TEV Indirect Texture Control
// ============================================================================

static void GX__SetTevDirect_80038460_gx(uint32_t s) { GXSetTevDirect((GXTevStageID)s); }
GX_DEFERRED_OVERRIDE_VOID(80038460, GX__SetTevDirect_80038460, (uint32_t s), (s));

static void GX__SetTevIndWarp_800384b0_gx(uint32_t ts, uint32_t is, uint32_t so, uint32_t rm, uint32_t ms) {
    GXSetTevIndWarp((GXTevStageID)std::min(ts, 15u), (GXIndTexStageID)std::min(is, 3u),
        (GXBool)so, (GXBool)rm, (GXIndTexMtxID)ms);
}
GX_DEFERRED_OVERRIDE_VOID(800384b0, GX__SetTevIndWarp_800384b0, (uint32_t ts, uint32_t is, uint32_t so, uint32_t rm, uint32_t ms), (ts, is, so, rm, ms));

static void GX__SetTevIndirect_800380c0_gx(uint32_t ts, uint32_t is, uint32_t f, uint32_t bs, uint32_t ms, uint32_t ws, uint32_t wt, uint32_t ap, uint32_t il, uint32_t as) {
    GXSetTevIndirect((GXTevStageID)std::min(ts,15u), (GXIndTexStageID)std::min(is,3u), (GXIndTexFormat)f,
        (GXIndTexBiasSel)bs, (GXIndTexMtxID)ms, (GXIndTexWrap)ws, (GXIndTexWrap)wt,
        (GXBool)ap, (GXBool)il, (GXIndTexAlphaSel)as);
}
GX_DEFERRED_OVERRIDE_VOID(800380c0, GX__SetTevIndirect_800380c0, (uint32_t ts, uint32_t is, uint32_t f, uint32_t bs, uint32_t ms, uint32_t ws, uint32_t wt, uint32_t ap, uint32_t il, uint32_t as), (ts, is, f, bs, ms, ws, wt, ap, il, as));

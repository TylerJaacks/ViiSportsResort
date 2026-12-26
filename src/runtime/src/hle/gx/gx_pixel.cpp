// gx_pixel.cpp - Pixel Processing, Blending, and Fog
#include "gx_internal.h"

#include <cstdio>

// ============================================================================
// Blend Mode
// ============================================================================

static void GX__SetBlendMode_800390f0_gx(uint32_t t, uint32_t s, uint32_t d, uint32_t op) {
    GXSetBlendMode(static_cast<GXBlendMode>(t), static_cast<GXBlendFactor>(s),
                   static_cast<GXBlendFactor>(d), static_cast<GXLogicOp>(op));
}
GX_DEFERRED_OVERRIDE_VOID(800390f0, GX__SetBlendMode_800390f0, (uint32_t t, uint32_t s, uint32_t d, uint32_t op), (t, s, d, op));

static void GX__SetColorUpdate_80039140_gx(uint32_t en) {
    GXSetColorUpdate(static_cast<GXBool>(en));
}
GX_DEFERRED_OVERRIDE_VOID(80039140, GX__SetColorUpdate_80039140, (uint32_t en), (en));

static void GX__SetAlphaUpdate_80039170_gx(uint32_t en) {
    GXSetAlphaUpdate(static_cast<GXBool>(en));
}
GX_DEFERRED_OVERRIDE_VOID(80039170, GX__SetAlphaUpdate_80039170, (uint32_t en), (en));

// ============================================================================
// Z Buffer
// ============================================================================

static void GX__SetZMode_800391A0_gx(uint32_t ce, uint32_t f, uint32_t ue) {
    GXSetZMode(static_cast<GXBool>(ce), static_cast<GXCompare>(f), static_cast<GXBool>(ue));
}
GX_DEFERRED_OVERRIDE_VOID(800391A0, GX__SetZMode_800391A0, (uint32_t ce, uint32_t f, uint32_t ue), (ce, f, ue));

static void GX__SetZCompLoc_800391E0_gx(uint32_t bt) {
    GXSetZCompLoc(static_cast<GXBool>(bt));
}
GX_DEFERRED_OVERRIDE_VOID(800391E0, GX__SetZCompLoc_800391E0, (uint32_t bt), (bt));

// ============================================================================
// Pixel Format and Dither
// ============================================================================

static void GX__SetPixelFmt_80039210_gx(uint32_t pf, uint32_t zf) {
    GXSetPixelFmt(static_cast<GXPixelFmt>(pf), static_cast<GXZFmt16>(zf));
}
GX_DEFERRED_OVERRIDE_VOID(80039210, GX__SetPixelFmt_80039210, (uint32_t pf, uint32_t zf), (pf, zf));

static void GX__SetDither_800392C0_gx(uint32_t d) {
    GXSetDither(static_cast<GXBool>(d));
}
GX_DEFERRED_OVERRIDE_VOID(800392C0, GX__SetDither_800392C0, (uint32_t d), (d));

static void GX__SetDstAlpha_800392f0_gx(uint32_t en, uint32_t a) {
    GXSetDstAlpha(static_cast<GXBool>(en), static_cast<u8>(a));
}
GX_DEFERRED_OVERRIDE_VOID(800392f0, GX__SetDstAlpha_800392f0, (uint32_t en, uint32_t a), (en, a));

// ============================================================================
// Fog and Alpha Compare
// ============================================================================

static void GX__SetFog_gx(uint32_t t, float sz, float ez, float nz, float fz, uint32_t colorWord) {
    GXSetFog((GXFogType)t, sz, ez, nz, fz, DecodeGxColor(colorWord));
}
float GxVrNearClampUnits(); // gx_transform.cpp

extern "C" void GX__SetFog_80038c50(uint32_t t, float sz, float ez, float nz, float fz, uint32_t cp) {
    // VR near-plane clamp (gx_transform.cpp ClampVrNearPlane): main perspective views draw with a nearer plane n2
    // than the game's camera near, so perspective fog built for the camera near reads depth n/n2 times too far
    // (fog starts too close and jumps when the game switches between its near 1 and near 10 cameras). Build it
    // for the clamped plane instead, as the clamp does for the projection (n > n2 only, far kept).
    const float n2 = GxVrNearClampUnits();
    const bool persp = (t & 0x8u) == 0u && t != 0u;
    const float gameNear = nz;
    if (persp && n2 > 0.f && nz > n2 && fz > nz) {
        nz = n2;
    }
    if (t != 0u && n2 > 0.f) {
        static uint32_t s_logs = 0;
        static float s_lastS = 0.f, s_lastE = 0.f, s_lastN = 0.f, s_lastF = 0.f;
        static uint32_t s_lastT = 0;
        if ((t != s_lastT || sz != s_lastS || ez != s_lastE || gameNear != s_lastN || fz != s_lastF) && s_logs < 60u) {
            ++s_logs;
            s_lastT = t; s_lastS = sz; s_lastE = ez; s_lastN = gameNear; s_lastF = fz;
            std::fprintf(stderr, "[wsr-vr] fog type=%u start=%.1f end=%.1f near=%.2f far=%.1f -> near=%.2f\n", t, sz,
                         ez, gameNear, fz, nz);
        }
    }
    // The colour is copied out of guest memory at call time, as the SDK does.
    GxThread::Post(&GX__SetFog_gx, t, sz, ez, nz, fz, Memory::Read32(cp));
}
PPC_NATIVE_OVERRIDE_VOID(80038c50, GX__SetFog_80038c50, (uint32_t t, float sz, float ez, float nz, float fz, uint32_t cp), (t, sz, ez, nz, fz, cp));

static void GX__SetAlphaCompare_800389F0_gx(uint32_t c0, uint32_t r0, uint32_t op, uint32_t c1, uint32_t r1) {
    g_alphaCompareValid = true;
    GXSetAlphaCompare((GXCompare)c0, (u8)r0, (GXAlphaOp)op, (GXCompare)c1, (u8)r1);
}
GX_DEFERRED_OVERRIDE_VOID(800389F0, GX__SetAlphaCompare_800389F0, (uint32_t c0, uint32_t r0, uint32_t op, uint32_t c1, uint32_t r1), (c0, r0, op, c1, r1));

static void GX__SetZTexture_80038a30_gx(uint32_t op, uint32_t f, uint32_t b) { GXSetZTexture((GXZTexOp)op, (GXTexFmt)f, b); }
GX_DEFERRED_OVERRIDE_VOID(80038a30, GX__SetZTexture_80038a30, (uint32_t op, uint32_t f, uint32_t b), (op, f, b));

// ============================================================================
// Culling and Clipping
// ============================================================================

static void GX__SetCullMode_80035ac0_gx(uint32_t m) {
    GXSetCullMode(static_cast<GXCullMode>(m));
}
GX_DEFERRED_OVERRIDE_VOID(80035ac0, GX__SetCullMode_80035ac0, (uint32_t m), (m));

static void GX__SetCoPlanar_80035b10_gx(uint32_t en) { GXSetCoPlanar((GXBool)en); }
GX_DEFERRED_OVERRIDE_VOID(80035b10, GX__SetCoPlanar_80035b10, (uint32_t en), (en));

static void GX__SetClipMode_80039f30_gx(uint32_t m) { GXSetClipMode((GXClipMode)m); }
GX_DEFERRED_OVERRIDE_VOID(80039f30, GX__SetClipMode_80039f30, (uint32_t m), (m));

#pragma once

#include "gx.hpp"
// MaxInterpolatedFrames / FrameInterpolationDrawIdentity, and the interpolation API that build_uniform feeds.
#include "frame_interpolation.hpp"

namespace aurora::gx {
struct UniformReplayLayout {
  uint32_t projectionOffset = 0;
  uint32_t positionOffset = 0;
  uint32_t normalOffset = 0;
  uint32_t positionMatrixMask = 0;
  // The position-memory matrices of positionMatrixMask that only a texgen reads, never the vertex
  // position. NW4R's projection mapping (Rainbow Road's road, Coconut Mall's glass) casts a texture
  // from the camera through GX_PNMTX0, which the compacted layout stages apart from the current
  // matrix. The eyes leave these as recorded: through the eye's view, the texture would be cast
  // from the headset and follow the head. Interpolation still treats them as position matrices.
  // In the absolute layout one staged matrix serves both readers, so nothing is marked there.
  uint32_t texgenMatrixMask = 0;
  // Byte offset of the draw's GX::MaxLights light array (gx::Light, view space), or 0 when the draw
  // has no lighting. The eyes rotate these into eye space with the normals, so N.L and the
  // specular half-angle keep the values the game's camera gave them (light.pos is affine, light.dir
  // linear); left alone they stay in the game camera's space while the normals move to the eye's.
  uint32_t lightsOffset = 0;
  // Position-memory entries read by an environment-mapped texgen (GX_TG_NRM through a literal matrix,
  // UniformMatrixLayout::normalTexgenMask). Their 3x3 part holds the game camera's rotation, so the eyes
  // pre-multiply it by their own rotation, as with normals; otherwise the reflection follows the flat camera.
  uint32_t normalTexgenMatrixMask = 0;
  // Byte offset of the MaxPTTexMtx post-transform matrices (0 when the draw has none) and the ones the eyes
  // multiply by inverse(viewFromScene) (UniformMatrixLayout::eyePostMtxMask): absolute-layout texgens through an
  // eye-transformed position row then map back to the game view the post matrix was built for.
  uint32_t postMtxOffset = 0;
  uint32_t eyePostMtxMask = 0;
  uint8_t positionMatrixCount = 0;
  uint8_t normalMatrixCount = 0;
  bool perspective = false;
  bool hudScreenPerspective = false;
  // A hudScreenPerspective draw in a small viewport that the eyes keep: a 3D model that is part of the HUD
  // (aurora_set_stereo_hud_models). Other small views drawn after the scene are thumbnails and stay out.
  bool hudModel = false;
  // Left out of the stereo eyes (prepare_stereo_replay_uniforms: a menu layout-camera Mii drawn
  // before any 2D menu draw, after the Mii was picked). The mono frame keeps it.
  bool eyeSkip = false;
  // An orthographic draw that writes nothing but depth, over whatever is there: it resets the depth
  // buffer between two layers of the 3D world (aurora_set_stereo_layered_world).
  bool depthReset = false;
  bool indexedMatrices = false;
  DrawVertexMotion vertexMotion{};
  // A 2D draw compositing the framebuffer back over itself: bloom, blur and the
  // rest of the native post-processing chain. It belongs to the rendered image,
  // not to the game's 2D layer, so it must stay where the game aimed it.
  bool nativeEfbEffect = false;
  // For a native effect that samples a freshly produced, frame-sized depth copy: that
  // copy. Mario Kart Wii draws a ghost kart alone into the cleared EFB, copies the
  // frame's colour and depth out, draws the race, then blends the copies back with one
  // such quad. The pass that resolved the copy holds the ghost's own perspective draws,
  // which an eye re-issues in this quad's place (gfx::link_composite_source) instead of
  // stamping the desktop's flat image of the ghost over its own view.
  const gfx::TextureRef* compositeDepthCopy = nullptr;
  // compositeDepthCopy is a frame-sized colour copy laid over the whole frame with
  // SRCALPHA/INVSRCALPHA instead (Wii Sports Resort Speed Slice draws the neighbouring fighter
  // alone into the cleared EFB, copies it out and lays it faintly over the next frame's
  // image). Its source is matched by shape, not pointer, since the game alternates two copies
  // (link_composite_source), and only a pass with a handful of draws qualifies.
  bool compositeColorCopy = false;
  // TEMP (ViiSports Golf shadows on Quest): draw classes the eye replay can leave out live with
  // `adb shell setprop debug.viisports.skip <mask>` (gfx/common.cpp). 1 persp sampling a recent R8 copy
  // 400x400, 2 persp sampling another recent R8 copy, 4 persp sampling a recent non-R8 copy, 8 persp
  // blended without a recent copy, 16 persp with colour updates off, 32 persp writing destination alpha only.
  uint8_t debugClass = 0;
};

struct UniformRanges {
  gfx::Range current;
  std::array<gfx::Range, MaxInterpolatedFrames> interpolated;
  gfx::Range previous;
  UniformReplayLayout replayLayout;
};

ShaderInfo build_shader_info(const ShaderConfig& config) noexcept;
Light prepare_shader_light(Light light) noexcept;
UniformRanges build_uniform(const ShaderInfo& info, uint32_t vtxStart, const BindGroupRanges& ranges,
                            const FrameInterpolationDrawIdentity& drawIdentity, bool perspective,
                            uint16_t usedPnMtxMask = 1, DrawVertexMotion vertexMotion = {},
                            const DrawVertexShape& vertexShape = {}) noexcept;
u8 color_channel(GXChannelID id) noexcept;
}; // namespace aurora::gx

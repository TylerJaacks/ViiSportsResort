#pragma once

#include "webgpu/gpu.hpp"

#include <aurora/math.hpp>

// Recording mode (aurora_set_stereo_recording). Everything but set and enabled belongs to the frame worker.
namespace aurora::stereo_recording {

void set(bool enabled, float height, bool steady) noexcept;
bool enabled() noexcept;

// Draws the 16:9 picture from a finished eye that has no panel over it yet. Returns the picture, for the fade, or null
// if nothing was drawn. At most once per submission.
const wgpu::TextureView* draw(const wgpu::CommandEncoder& encoder, const webgpu::TextureWithSampler& source,
                              const Mat4x4<float>& projection, const Mat3x4<float>& viewFromCenter) noexcept;

// The last picture for g_CopyPipeline; null before the first.
wgpu::BindGroup picture() noexcept;
void forget() noexcept;
void shutdown() noexcept;

} // namespace aurora::stereo_recording

#include "stereo_recording.hpp"

#include "stereo_recording_draw.hpp"
#include "webgpu/gpu.hpp"

#include <atomic>
#include <chrono>

namespace aurora::stereo_recording {
using webgpu::g_device;
using webgpu::g_queue;
namespace {
constexpr const char* kShader = R"(
struct Uniform { x: vec4f, y: vec4f, w: vec4f };
@group(0) @binding(0) var<uniform> eye: Uniform;
@group(0) @binding(1) var eye_sampler: sampler;
@group(0) @binding(2) var eye_texture: texture_2d<f32>;
struct Out { @builtin(position) pos: vec4f, @location(0) uv: vec2f };
@vertex fn vs_main(@builtin(vertex_index) i: u32) -> Out {
  let p = vec2f(f32(i & 1u) * 2.0, f32(i >> 1u) * 2.0);
  return Out(vec4f(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0), p);
}
@fragment fn fs_main(in: Out) -> @location(0) vec4f {
  let p = vec3f(in.uv, 1.0);
  let uv = vec2f(dot(eye.x.xyz, p), dot(eye.y.xyz, p)) / dot(eye.w.xyz, p);
  return vec4f(textureSampleLevel(eye_texture, eye_sampler, uv, 0.0).rgb, 1.0);
}
)";

std::atomic_bool g_enabled{false};
std::atomic_bool g_steady{false};
std::atomic<float> g_height{0.f};

// The frame worker's.
struct State {
  wgpu::RenderPipeline pipeline;
  wgpu::BindGroupLayout layout;
  wgpu::TextureFormat format = wgpu::TextureFormat::Undefined;
  wgpu::Buffer uniform;
  wgpu::TextureView source;
  wgpu::BindGroup sourceGroup;
  webgpu::TextureWithSampler picture;
  wgpu::BindGroup pictureGroup;
  bool drawn = false;
  Steadier steadier;
  std::chrono::steady_clock::time_point last{};
};
State g_state;

bool ensure_pipeline() {
  auto& state = g_state;
  const auto format = webgpu::g_graphicsConfig.surfaceConfiguration.format;
  if (state.pipeline && state.format == format) {
    return true;
  }
  state = {};
  wgpu::ShaderSourceWGSL source{};
  source.code = kShader;
  const wgpu::ShaderModuleDescriptor moduleDescriptor{.nextInChain = &source, .label = "Recording picture module"};
  const auto module = g_device.CreateShaderModule(&moduleDescriptor);
  const std::array entries{
      wgpu::BindGroupLayoutEntry{
          .binding = 0,
          .visibility = wgpu::ShaderStage::Fragment,
          .buffer = wgpu::BufferBindingLayout{.type = wgpu::BufferBindingType::Uniform, .minBindingSize = 48},
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 1,
          .visibility = wgpu::ShaderStage::Fragment,
          .sampler = wgpu::SamplerBindingLayout{.type = wgpu::SamplerBindingType::Filtering},
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 2,
          .visibility = wgpu::ShaderStage::Fragment,
          .texture = wgpu::TextureBindingLayout{.sampleType = wgpu::TextureSampleType::Float,
                                                .viewDimension = wgpu::TextureViewDimension::e2D},
      },
  };
  const wgpu::BindGroupLayoutDescriptor layoutDescriptor{
      .label = "Recording picture bind group layout", .entryCount = entries.size(), .entries = entries.data()};
  state.layout = g_device.CreateBindGroupLayout(&layoutDescriptor);
  const wgpu::PipelineLayoutDescriptor pipelineLayoutDescriptor{
      .label = "Recording picture pipeline layout", .bindGroupLayoutCount = 1, .bindGroupLayouts = &state.layout};
  const auto pipelineLayout = g_device.CreatePipelineLayout(&pipelineLayoutDescriptor);
  const wgpu::ColorTargetState target{.format = format, .writeMask = wgpu::ColorWriteMask::All};
  const wgpu::FragmentState fragment{.module = module, .entryPoint = "fs_main", .targetCount = 1, .targets = &target};
  const wgpu::RenderPipelineDescriptor descriptor{
      .label = "Recording picture pipeline",
      .layout = pipelineLayout,
      .vertex = wgpu::VertexState{.module = module, .entryPoint = "vs_main"},
      .primitive = wgpu::PrimitiveState{.topology = wgpu::PrimitiveTopology::TriangleList,
                                        .cullMode = wgpu::CullMode::None},
      .multisample = wgpu::MultisampleState{.count = 1, .mask = UINT32_MAX},
      .fragment = &fragment,
  };
  state.pipeline = g_device.CreateRenderPipeline(&descriptor);
  const wgpu::BufferDescriptor bufferDescriptor{
      .label = "Recording picture uniform",
      .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
      .size = 48,
  };
  state.uniform = g_device.CreateBuffer(&bufferDescriptor);
  state.picture = webgpu::create_render_texture(kWidth, kHeight, 1);
  state.pictureGroup = webgpu::create_copy_bind_group(state.picture);
  state.format = format;
  return static_cast<bool>(state.pipeline);
}
} // namespace

void set(bool enabled, float height, bool steady) noexcept {
  g_height.store(height, std::memory_order_relaxed);
  g_steady.store(steady, std::memory_order_relaxed);
  g_enabled.store(enabled, std::memory_order_release);
}

bool enabled() noexcept { return g_enabled.load(std::memory_order_acquire); }

const wgpu::TextureView* draw(const wgpu::CommandEncoder& encoder, const webgpu::TextureWithSampler& source,
                              const Mat4x4<float>& projection, const Mat3x4<float>& viewFromCenter) noexcept {
  const Rect eye = eye_rect(projection);
  if (!enabled() || !source.view || !(eye.halfWidth > 0.f) || !(eye.halfHeight > 0.f) || !ensure_pipeline()) {
    return nullptr;
  }
  auto& state = g_state;
  const bool steady = g_steady.load(std::memory_order_relaxed);
  const Rect picture = picture_rect(eye, g_height.load(std::memory_order_relaxed), steady);
  Mat3 eyeFromCamera{1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f};
  const auto now = std::chrono::steady_clock::now();
  if (steady) {
    eyeFromCamera = state.steadier.Update(rotation_of(viewFromCenter), picture, eye,
                                          std::chrono::duration<float>(now - state.last).count());
  } else {
    state.steadier.Reset();
  }
  state.last = now;
  const Mat3 m = eye_uv_from_picture_uv(eyeFromCamera, picture, eye);
  const std::array<float, 12> uniform{m[0], m[1], m[2], 0.f, m[3], m[4], m[5], 0.f, m[6], m[7], m[8], 0.f};
  // One picture a submission, so nothing still to be submitted reads the old values.
  g_queue.WriteBuffer(state.uniform, 0, uniform.data(), sizeof(uniform));

  // The eye's texture is replaced when its size changes; holding the view keeps its address from being used again.
  if (!state.sourceGroup || state.source.Get() != source.view.Get()) {
    const std::array entries{
        wgpu::BindGroupEntry{.binding = 0, .buffer = state.uniform, .size = 48},
        wgpu::BindGroupEntry{.binding = 1, .sampler = state.picture.sampler},
        wgpu::BindGroupEntry{.binding = 2, .textureView = source.view},
    };
    const wgpu::BindGroupDescriptor descriptor{.label = "Recording picture bind group",
                                               .layout = state.layout,
                                               .entryCount = entries.size(),
                                               .entries = entries.data()};
    state.sourceGroup = g_device.CreateBindGroup(&descriptor);
    state.source = source.view;
  }
  const wgpu::RenderPassColorAttachment attachment{
      .view = state.picture.view, .loadOp = wgpu::LoadOp::Clear, .storeOp = wgpu::StoreOp::Store};
  const wgpu::RenderPassDescriptor descriptor{
      .label = "Recording picture", .colorAttachmentCount = 1, .colorAttachments = &attachment};
  const auto pass = encoder.BeginRenderPass(&descriptor);
  pass.SetPipeline(state.pipeline);
  pass.SetBindGroup(0, state.sourceGroup, 0, nullptr);
  pass.Draw(3);
  pass.End();
  state.drawn = true;
  return &state.picture.view;
}

wgpu::BindGroup picture() noexcept { return enabled() && g_state.drawn ? g_state.pictureGroup : wgpu::BindGroup{}; }

void forget() noexcept {
  g_state.drawn = false;
  g_state.steadier.Reset();
}

void shutdown() noexcept { g_state = {}; }

} // namespace aurora::stereo_recording

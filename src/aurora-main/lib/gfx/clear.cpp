#include "clear.hpp"

#include "stereo_multiview.hpp"
#include "../webgpu/gpu.hpp"
#include "tracy/Tracy.hpp"

#include <algorithm>
#include <array>

namespace {
wgpu::ColorWriteMask clear_write_mask(bool clearColor, bool clearAlpha) {
  auto writeMask = wgpu::ColorWriteMask::None;
  if (clearColor) {
    writeMask |= wgpu::ColorWriteMask::Red | wgpu::ColorWriteMask::Green | wgpu::ColorWriteMask::Blue;
  }
  if (clearAlpha) {
    writeMask |= wgpu::ColorWriteMask::Alpha;
  }
  return writeMask;
}
} // namespace

namespace aurora::gfx::clear {

using webgpu::g_device;
using webgpu::g_graphicsConfig;

wgpu::RenderPipeline create_pipeline(const PipelineConfig& config) {
  ZoneScoped;
  wgpu::ShaderSourceWGSL sourceDescriptor{};
  sourceDescriptor.code = R"""(
struct VertexOutput {
    @builtin(position) pos: vec4<f32>,
};

struct ClearUniform {
    depth: f32,
};

struct FragmentOutput {
    @location(0) color: vec4<f32>,
    @builtin(frag_depth) depth: f32,
};

@group(1) @binding(0) var<uniform> clear: ClearUniform;

var<private> pos: array<vec2<f32>, 3> = array<vec2<f32>, 3>(
    vec2(-1.0, 1.0),
    vec2(-1.0, -3.0),
    vec2(3.0, 1.0),
);

@vertex
fn vs_main(@builtin(vertex_index) vtxIdx: u32) -> VertexOutput {
    var out: VertexOutput;
    out.pos = vec4<f32>(pos[vtxIdx], 0.0, 1.0);
    return out;
}

@fragment
fn fs_main() -> FragmentOutput {
    var out: FragmentOutput;
    out.color = vec4<f32>(1.0);
    out.depth = clear.depth;
    return out;
}
)""";
  const wgpu::ShaderModuleDescriptor moduleDescriptor{
      .nextInChain = &sourceDescriptor,
      .label = "EFB Clear Module",
  };
  auto module = g_device.CreateShaderModule(&moduleDescriptor);
  const std::array layouts{
      g_staticBindGroupLayout,
      g_uniformBindGroupLayout,
  };
  const wgpu::PipelineLayoutDescriptor layoutDescriptor{
      .label = "EFB Clear Pipeline Layout",
      .bindGroupLayoutCount = layouts.size(),
      .bindGroupLayouts = layouts.data(),
  };
  auto pipelineLayout = g_device.CreatePipelineLayout(&layoutDescriptor);
  constexpr wgpu::BlendState blendState{
      .color =
          wgpu::BlendComponent{
              .operation = wgpu::BlendOperation::Add,
              .srcFactor = wgpu::BlendFactor::Constant,
              .dstFactor = wgpu::BlendFactor::Zero,
          },
      .alpha =
          wgpu::BlendComponent{
              .operation = wgpu::BlendOperation::Add,
              .srcFactor = wgpu::BlendFactor::Constant,
              .dstFactor = wgpu::BlendFactor::Zero,
          },
  };
  const wgpu::ColorTargetState colorTarget{
      .format = g_graphicsConfig.surfaceConfiguration.format,
      .blend = &blendState,
      .writeMask = clear_write_mask(config.clearColor, config.clearAlpha),
  };
  const wgpu::FragmentState fragmentState{
      .module = module,
      .entryPoint = "fs_main",
      .targetCount = 1,
      .targets = &colorTarget,
  };
  const wgpu::DepthStencilState depthStencil{
      .format = config.stereoStencil ? wgpu::TextureFormat::Depth24PlusStencil8 : g_graphicsConfig.depthFormat,
      .depthWriteEnabled = config.clearDepth,
      .depthCompare = wgpu::CompareFunction::Always,
  };
  const auto label = fmt::format("EFB Clear Pipeline (color {}, alpha {}, depth {})", config.clearColor,
                                 config.clearAlpha, config.clearDepth);
  wgpu::RenderPipelineDescriptor pipelineDescriptor{
      .label = label.c_str(),
      .layout = pipelineLayout,
      .vertex =
          wgpu::VertexState{
              .module = module,
              .entryPoint = "vs_main",
          },
      .primitive =
          wgpu::PrimitiveState{
              .topology = wgpu::PrimitiveTopology::TriangleList,
          },
      .depthStencil = &depthStencil,
      .multisample =
          wgpu::MultisampleState{
              .count = config.msaaSamples,
          },
      .fragment = &fragmentState,
  };
  if (config.multiview && !stereo_multiview::supported()) {
    // A stored multiview recipe on a device without the feature: never bound.
    return {};
  }
#if defined(WGPU_DAWN_RENDER_PIPELINE_MULTIVIEW_INIT)
  wgpu::DawnRenderPipelineMultiview multiview{};
  multiview.viewMask = stereo_multiview::kViewMask;
  if (config.multiview) {
    pipelineDescriptor.nextInChain = &multiview;
  }
#endif
  return g_device.CreateRenderPipeline(&pipelineDescriptor);
}

void render(const DrawData& data, const wgpu::RenderPassEncoder& pass, const wgpu::Extent3D& targetSize,
            PipelineRef& currentPipeline) {
  if (!bind_pipeline(data.pipeline, pass, currentPipeline)) {
    return;
  }

  const std::array offsets{data.uniformRange.offset};
  pass.SetBindGroup(1, g_uniformBindGroup, offsets.size(), offsets.data());
  pass.SetBlendConstant(&data.color);
  pass.SetViewport(0.f, 0.f, static_cast<float>(targetSize.width), static_cast<float>(targetSize.height), 0.f, 1.f);
  if (data.useScissor) {
    const auto x = static_cast<uint32_t>(std::clamp<int32_t>(data.scissor.x, 0, static_cast<int32_t>(targetSize.width)));
    const auto y = static_cast<uint32_t>(std::clamp<int32_t>(data.scissor.y, 0, static_cast<int32_t>(targetSize.height)));
    const auto right = static_cast<uint32_t>(std::clamp<int32_t>(
        data.scissor.x + data.scissor.width, 0, static_cast<int32_t>(targetSize.width)));
    const auto bottom = static_cast<uint32_t>(std::clamp<int32_t>(
        data.scissor.y + data.scissor.height, 0, static_cast<int32_t>(targetSize.height)));
    if (right <= x || bottom <= y) {
      return;
    }
    pass.SetScissorRect(x, y, right - x, bottom - y);
  } else {
    pass.SetScissorRect(0, 0, targetSize.width, targetSize.height);
  }
  pass.Draw(3);
}

namespace {
struct HudDepthPipelineEntry {
  uint32_t msaaSamples = 0;
  bool multiview = false;
  bool reversedDepth = false;
  wgpu::TextureFormat colorFormat = wgpu::TextureFormat::Undefined;
  wgpu::TextureFormat depthFormat = wgpu::TextureFormat::Undefined;
  wgpu::RenderPipeline pipeline;
};

constexpr size_t kMaxHudDepthPipelines = 8;
HudDepthPipelineEntry g_hudDepthPipelines[kMaxHudDepthPipelines];
size_t g_hudDepthPipelineCount = 0;

wgpu::RenderPipeline get_hud_depth_pipeline(uint32_t msaaSamples, bool multiview, bool reversedDepth,
                                            wgpu::TextureFormat colorFormat, wgpu::TextureFormat depthFormat) {
  for (size_t i = 0; i < g_hudDepthPipelineCount; ++i) {
    const auto& entry = g_hudDepthPipelines[i];
    if (entry.msaaSamples == msaaSamples && entry.multiview == multiview &&
        entry.reversedDepth == reversedDepth && entry.colorFormat == colorFormat &&
        entry.depthFormat == depthFormat) {
      return entry.pipeline;
    }
  }

  const char* depthLiteral = reversedDepth ? "0.0" : "1.0";
  char wgslSource[512];
  std::snprintf(wgslSource, sizeof(wgslSource), R"(
@vertex
fn vs_main(@builtin(vertex_index) idx: u32) -> @builtin(position) vec4<f32> {
    let x = f32((idx & 1u) << 2u) - 1.0;
    let y = f32((idx & 2u) << 1u) - 1.0;
    return vec4<f32>(x, y, %s, 1.0);
}

@fragment
fn fs_main() {}
)",
                depthLiteral);

  wgpu::ShaderSourceWGSL wgsl{};
  wgsl.code = wgslSource;
  wgpu::ShaderModuleDescriptor shaderDesc{
      .nextInChain = &wgsl,
      .label = "HUD Depth Clear Shader",
  };
  wgpu::ShaderModule shader = webgpu::g_device.CreateShaderModule(&shaderDesc);

  wgpu::ColorTargetState colorTarget{
      .format = colorFormat,
      .writeMask = wgpu::ColorWriteMask::None,
  };
  wgpu::FragmentState fragment{
      .module = shader,
      .entryPoint = "fs_main",
      .targetCount = 1,
      .targets = &colorTarget,
  };
  wgpu::DepthStencilState depthStencil{
      .format = depthFormat,
      .depthWriteEnabled = wgpu::OptionalBool::True,
      .depthCompare = wgpu::CompareFunction::Always,
      .stencilFront =
          {
              .compare = wgpu::CompareFunction::Always,
              .failOp = wgpu::StencilOperation::Keep,
              .depthFailOp = wgpu::StencilOperation::Keep,
              .passOp = wgpu::StencilOperation::Keep,
          },
      .stencilBack =
          {
              .compare = wgpu::CompareFunction::Always,
              .failOp = wgpu::StencilOperation::Keep,
              .depthFailOp = wgpu::StencilOperation::Keep,
              .passOp = wgpu::StencilOperation::Keep,
          },
      .stencilReadMask = 0u,
      .stencilWriteMask = 0u,
  };
  wgpu::PipelineLayoutDescriptor layoutDesc{
      .label = "HUD Depth Clear Layout",
      .bindGroupLayoutCount = 0,
      .bindGroupLayouts = nullptr,
  };
  wgpu::PipelineLayout layout = webgpu::g_device.CreatePipelineLayout(&layoutDesc);
  wgpu::RenderPipelineDescriptor pipelineDesc{
      .label = "HUD Depth Clear Pipeline",
      .layout = layout,
      .vertex =
          {
              .module = shader,
              .entryPoint = "vs_main",
          },
      .primitive =
          {
              .topology = wgpu::PrimitiveTopology::TriangleList,
          },
      .depthStencil = &depthStencil,
      .multisample =
          {
              .count = msaaSamples,
              .mask = 0xFFFFFFFFu,
          },
      .fragment = &fragment,
  };
  if (multiview && !stereo_multiview::supported()) {
    return {};
  }
#if defined(WGPU_DAWN_RENDER_PIPELINE_MULTIVIEW_INIT)
  wgpu::DawnRenderPipelineMultiview multiviewDesc{};
  multiviewDesc.viewMask = stereo_multiview::kViewMask;
  if (multiview) {
    pipelineDesc.nextInChain = &multiviewDesc;
  }
#endif
  wgpu::RenderPipeline pipeline = webgpu::g_device.CreateRenderPipeline(&pipelineDesc);
  if (g_hudDepthPipelineCount < kMaxHudDepthPipelines) {
    g_hudDepthPipelines[g_hudDepthPipelineCount++] = {
        .msaaSamples = msaaSamples,
        .multiview = multiview,
        .reversedDepth = reversedDepth,
        .colorFormat = colorFormat,
        .depthFormat = depthFormat,
        .pipeline = pipeline,
    };
  }
  return pipeline;
}
} // namespace

void clear_hud_depth(const wgpu::RenderPassEncoder& pass, const wgpu::Extent3D& targetSize, uint32_t msaaSamples,
                     bool multiview, bool reversedDepth, wgpu::TextureFormat colorFormat,
                     wgpu::TextureFormat depthFormat) {
  wgpu::RenderPipeline pipeline =
      get_hud_depth_pipeline(msaaSamples, multiview, reversedDepth, colorFormat, depthFormat);
  pass.SetPipeline(pipeline);
  pass.SetViewport(0.f, 0.f, static_cast<float>(targetSize.width), static_cast<float>(targetSize.height), 0.f, 1.f);
  pass.SetScissorRect(0, 0, targetSize.width, targetSize.height);
  pass.Draw(3);
}

void shutdown_hud_depth() {
  for (size_t i = 0; i < g_hudDepthPipelineCount; ++i) {
    g_hudDepthPipelines[i].pipeline = nullptr;
  }
  g_hudDepthPipelineCount = 0;
}
} // namespace aurora::gfx::clear

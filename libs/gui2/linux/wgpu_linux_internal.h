// Internal shared definitions for the Linux wgpu-native renderer (libs/gui2/linux/wgpu_linux*.c).
// Non-inline internal symbols use the sb_wgpu_* prefix to avoid cross-TU collisions.
#pragma once

#include "gui2_linux.h"
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

#define MAX_QUADS   8192u
#define MAX_GLYPHS  32768u
#define MAX_ICONS   4096u
// The frame owns the first slots; shaped runs use two records each.
#define MAX_CLIPS   (UI_CLIP_CAP + 2u * (MAX_ICONS + MAX_GLYPHS / 4u))
#define MAX_STROKES 4096u
_Static_assert(MAX_CLIPS < 65536u, "glyph slots have 16 bits");
#define MAX_FROSTED 16u

typedef struct {
    float texel_step[2];
    float _pad[2];
} BlurUni;

struct Gui2LinuxGpu {
    WGPUInstance         instance;
    WGPUSurface          surface;
    WGPUAdapter          adapter;
    WGPUDevice           device;
    WGPUQueue            queue;
    WGPUShaderModule     shader;

    WGPUBindGroupLayout  main_bgl;
    WGPUBindGroupLayout  blur_bgl;
    WGPUBindGroupLayout  frost_bgl;
    WGPUPipelineLayout   main_pl;
    WGPUPipelineLayout   blur_pl;
    WGPUPipelineLayout   frost_pl;

    WGPURenderPipeline   stroke_pso;
    WGPURenderPipeline   quad_pso;
    WGPURenderPipeline   glyph_pso;
    WGPURenderPipeline   icon_pso;
    WGPURenderPipeline   blur_pso;
    WGPURenderPipeline   frost_pso;

    WGPUBuffer           uni_buf;
    WGPUBuffer           quad_buf;
    WGPUBuffer           glyph_buf;
    WGPUBuffer           icon_buf;
    WGPUBuffer           stroke_buf;
    WGPUBuffer           clip_buf;
    WGPUBuffer           blur_buf;
    WGPUBuffer           frost_buf;

    WGPUTexture          glyph_tex;
    WGPUTextureView      glyph_view;
    WGPUSampler          glyph_samp;
    WGPUTexture          icon_tex;
    WGPUTextureView      icon_view;
    WGPUSampler          icon_samp;
    WGPUSampler          linear_samp;
    WGPUBindGroup        main_bg;

    WGPUTexture          target_tex;
    WGPUTextureView      target_view;
    WGPUTexture          blur_tex[2];
    WGPUTextureView      blur_view[2];
    WGPUBindGroup        blur_bg[3];
    WGPUBindGroup        frost_bg;
    uint32_t             blur_w, blur_h;

    WGPUTextureFormat    target_fmt;
    WGPUTextureFormat    target_tex_fmt;
    uint32_t             width_pt, height_pt;
    uint32_t             px_w, px_h;
    uint32_t             buffer_scale;
    float                scale;
    uint32_t             frame_ix;
    bool                 headless;
    bool                 light_bg;
    bool                 surface_configured;

    Gui2LinuxText       *text;
    Gui2LinuxIcon       *icon;
    QuadInst            *quad_scratch;
    GlyphInst           *glyph_scratch;
    GlyphInst           *icon_scratch;
    StrokeInst          *stroke_scratch;
    ClipRect            *clip_scratch;
};

bool sb_wgpu_configure_targets(Gui2LinuxGpu *g);

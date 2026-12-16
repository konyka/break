# Direct Font Glyph Quad GPU Design

**Date:** 2026-12-16
**Status:** Implemented with focused Vulkan/OpenGL verification; the review fixes below are part of the final design

## Existing behavior and remaining gap

`font_draw_string` already produces the reference pass order, positions, UVs, colors and blend flags. `font_raster_quads` composites them on the CPU, and the existing `test_font_gpu` only uploads that finished image. The missing behavior is sampling the font-cache texture and rendering those quads on the GPU themselves.

The XML/blend constants cover more than the default alpha pair. This slice includes `ZERO`, `ONE`, `SRCALPHA`, `ONEMINUSSRCALPHA`, `DSTALPHA`, `ONEMINUSDSTALPHA`, `SRCCOL`, `ONEMINUSSRCCOL`, `DSTCOL`, and `ONEMINUSDSTCOL` (the exact existing `FONT_BLSRC_*` and `FONT_BLDST_*` values). It does not silently reduce the test to the default blend mode.

## Approaches

### A. Independent `ui/font_gpu` renderer (recommended)

Add a small renderer owning a nearest sampler, shared blend pipelines and a bounded pool of per-call texture/vertex-buffer resources. It consumes the existing `FontQuad` array and the single-channel cache coverage. This keeps the canvas atlas and run batching untouched and makes the new resource lifecycle and ordering rules directly testable.

### B. Extend `my_vgcanvas_break_rhi`

Add a font-cache texture and blend-specific pipelines to the canvas backend. This reuses some code but mixes two ownership models and requires every canvas run type to preserve ordering with ordinary solid/image runs. The immediate API would otherwise be restricted to standalone use and provide less useful integration.

### C. Keep CPU composition

Continue uploading the composited bitmap. This is simpler but does not close the stated direct-glyph-quad gap, so it is not an implementation of this slice.

## API and data flow

Introduce an opaque-to-the-caller-lifetime `FontGpu` state with:

```c
bool font_gpu_init(FontGpu *gpu, RHIDevice *device);
bool font_gpu_draw(FontGpu *gpu, RHICmdBuffer *cmd,
                   const u8 *coverage, u32 texture_width, u32 texture_height,
                   const FontQuad *quads, u32 quad_count,
                   u32 viewport_width, u32 viewport_height);
void font_gpu_destroy(FontGpu *gpu);
```

The caller owns a live command buffer and target binding. `font_gpu_draw` executes immediately in that stream; it does not pretend to be a canvas batch or reorder unrelated renderer passes. The input order from `font_draw_string` is preserved exactly. A zero quad count is a successful no-op.

For each draw:

1. Validate pointers, nonzero dimensions up to `RHI_MAX_DRAWABLE_DIMENSION`, vertex-count/size arithmetic, coordinates, computed NDC values, UVs and all blend flags before creating resources or submitting draw commands.
2. Expand single-byte coverage to RGBA with `R=G=B=255` and `A=coverage`, matching the existing `font.frag` shader. Create a fresh texture with the complete expansion as `initial_data` and sample with nearest filtering. Never update a texture referenced by an earlier call.
3. Convert each quad to six vertices `(x,y,u,v,r,g,b,a)` with eight floats. Colors are normalized by 255. Pixel coordinates use the same conversion as the RHI canvas: `x_ndc = x / viewport_width * 2 - 1`, `y_ndc = 1 - y / viewport_height * 2`. UVs remain the reference normalized values. Set a full-target viewport and scissor.
4. Create a fresh vertex buffer with the complete six-vertex array as `initial_data`. This avoids unchecked update APIs and preserves the inputs of earlier calls and in-flight frames.
5. Split only at changes of consecutive `blend_src`/`blend_dst` pairs. Create each needed pipeline on first use and share one vertex shader and one fragment shader across all 64 combinations. Bind the pipeline, this call's texture and vertex-buffer offset for each run, preserving first-seen order rather than sorting by pass or blend mode.

Invalid input, resource creation failure or exhaustion of the eight resource slots returns false. No draw is issued before validation and required pipelines/resources are ready. A resource slot is retired only after three observed changes of the backend frame-slot index; the index is not treated as an absolute frame number. Destruction is deferred while frame recording or an exclusive device operation is active. Otherwise it waits for device idle and releases every pipeline, shader, buffer, texture, sampler and CPU expansion allocation only on success. Busy or idle failure retains ownership so destruction can be retried after present/owner release and device quiescence.

## Blend-factor support

Add `RHIBlendFactor` and `RHIPipelineDesc.blend_src` / `blend_dst`:

```c
RHI_BLEND_DEFAULT = 0,
RHI_BLEND_ZERO,
RHI_BLEND_ONE,
RHI_BLEND_SRC_ALPHA,
RHI_BLEND_ONE_MINUS_SRC_ALPHA,
RHI_BLEND_DST_ALPHA,
RHI_BLEND_ONE_MINUS_DST_ALPHA,
RHI_BLEND_SRC_COLOR,
RHI_BLEND_ONE_MINUS_SRC_COLOR,
RHI_BLEND_DST_COLOR,
RHI_BLEND_ONE_MINUS_DST_COLOR
```

Map every value to the corresponding OpenGL, Vulkan, Metal and D3D12 RGB factor. Alpha uses the corresponding alpha-component factor: D3D12 forbids `*_COLOR` in `SrcBlendAlpha`/`DestBlendAlpha`, so `SRC_COLOR`, `DST_COLOR` and their inverse forms become `SRC_ALPHA`, `DST_ALPHA` and their inverse forms through the shared `rhi_d3d12_alpha_blend_factor` helper. A zero-initialized descriptor keeps the existing `SRC_ALPHA` / `ONE_MINUS_SRC_ALPHA` behavior, so all existing pipelines retain their semantics. `alpha_blend=false` still disables blending, and `alpha_blend_color_only` still disables only the secondary MRT target. Values outside the enum are rejected when creating a pipeline rather than silently falling back.

Extend `font_raster_quads` to implement the same additional source/destination color and alpha factors. The existing four factors and rounding remain unchanged. This is needed for an independent CPU expectation and does not justify changing the established blend formulas.

## Verification

TDD starts with a hand-computed CPU blend-factor case and a direct-GPU test that cannot compile before `font_gpu` exists. Add a real-font direct draw using the existing bitmap-font/cache/layout/quads chain, and compare GPU readback to the CPU-composited result while retaining the existing image-upload test.

Exercise all 64 source/destination blend combinations with a half-coverage texel and a non-opaque destination. Each case compares against the CPU model; the separate hand-computed case prevents the CPU model from being the sole oracle. Keep pixel comparison in canvas top-left coordinates and account for the existing bottom-row-first readback. Add separate regressions for two calls in one command buffer, two frames with distinct inputs, destruction while a frame is recording, and finite inputs whose computed NDC overflows. The old shared-resource implementation must fail the two-call regression, and destruction before frame end must retain ownership. Add a platform-independent D3D12 alpha-factor mapping test; do not describe it as a D3D12 device test.

For Vulkan initial data, use staged test-only hooks to fail the staging allocation after the main allocation, persistent host-visible mapping, buffer queue wait, and texture fence wait. Every case must return an invalid handle and recover after the injection is removed. Wait hooks perform the real wait before returning their synthetic error, so the tests do not strand live submissions. These hooks exist only in the designated test backend variant.

Run normal and ASan+UBSan focused tests and the full CTest suite. Exercise Vulkan and OpenGL on available real devices, using the repository's backend selector. Record the actual device/backend and readback differences. Lack of a device returns the existing skip code, not a pass. D3D12 and Metal require source/build coverage but are not claimed as real-device validation unless actually run. No new dependency, shader framework, or CPU-image-only substitute is allowed.

## Scope limits

This slice does not change glyph shaping, font discovery, text layout, the existing canvas atlas, or unrelated renderer blend behavior. It does not claim every CryFont feature, cross-platform bitwise identity, or successful validation on machines that were not exercised. `font_gpu_draw` consumes the already generated quads; it does not replace `font_draw_string` or move layout into shaders. Eight per-call resource slots bound calls retained across the current and preceding frames; a ninth simultaneously retained call fails rather than overwriting live input. This favors correctness and a bounded memory footprint over batching/performance, and is not a claim of production renderer integration.

# Direct Font Glyph Quads Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Draw existing `FontQuad` records directly from their coverage texture on the GPU, including every blend mode represented by the current font description constants, while preserving the existing CPU-composite path.

**Architecture:** Add a small `ui/font_gpu` renderer with its own texture, nearest sampler, growing vertex buffer and 64 on-demand blend pipelines. Extend `RHIPipelineDesc` with source/destination factors whose zero defaults preserve the old alpha blend. Extend the CPU raster only where the existing font constants already require source/destination-color or destination-alpha factors. Reuse `font.vert` / `font.frag`; do not touch the canvas atlas or its run batching.

**Tech Stack:** C11, existing `FontCache` / `FontDraw` / `FontRaster`, RHI OpenGL/Vulkan/Metal/D3D12, CMake/CTest, the existing bitmap font and offscreen readback tests.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-16-font-gpu-quads-design.md`. Do not replace direct quads with a CPU-composited image and do not add dependencies.
- Support all eight `FONT_BLSRC_*` and eight `FONT_BLDST_*` values, including source/destination color and destination alpha, for RGB and alpha. Map all four RHI backends and reject values outside `RHI_BLEND_ONE_MINUS_DST_COLOR` at pipeline creation.
- `RHI_BLEND_DEFAULT=0` must preserve `SRC_ALPHA` / `ONE_MINUS_SRC_ALPHA` for old descriptors. `alpha_blend=false` still disables blending and `alpha_blend_color_only` still disables only the secondary MRT target.
- Reuse the reference quad order. Split only at consecutive blend-pair changes and upload all vertices for a call before issuing any draw. Never reorder by pass or blend pair.
- The `FontGpu` caller owns the command buffer and target. `font_gpu_draw` executes immediately, sets the full-target viewport/scissor and uses `x_ndc=x/w*2-1`, `y_ndc=1-y/h*2`. Coverage expands to white RGB plus alpha, sampled with nearest filtering.
- Invalid input or resource failure returns false before any draw. Texture storage is replaced when dimensions change; the vertex buffer only grows. Every pipeline, shader, texture, sampler, buffer and CPU expansion allocation has a matching destroy.
- `font_raster_quads` keeps its established coordinate, coverage, alpha and rounding rules. Only add the missing factor semantics required by the existing constants; update the old unsupported-mode assertion with an independently computed expected value instead of deleting coverage.
- Run from `/home/timeshift/opensource/break` on the user-authorized `master` checkout. Use `build-predict` for normal tests and `build-cry-asan` with `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1` and `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`.
- GPU tests run from `engine` so `shaders/` resolves. Use `BREAK_RHI_BACKEND=opengl` for the explicit OpenGL run. Device absence returns 77 and is a skip, not a pass. D3D12/Metal are not claimed as real-device results unless actually run.
- Use TDD and retain all temporary-mutation evidence only in the report, never in committed code. The archive contract reads `git archive HEAD`, so commit implementation before full CTest and push only after final contracts and independent review pass.

---

### Task 1: Blend factors and the CPU oracle

**Files:**
- Modify: `engine/src/rhi/rhi.h` (new `RHIBlendFactor`, descriptor fields, validation helper).
- Modify: `engine/src/rhi/rhi_vk.c`, `engine/src/rhi/rhi_gl.c`, `engine/src/rhi/rhi_metal.m`, `engine/src/rhi/rhi_d3d12.c`.
- Modify: `engine/src/ui/font_raster.c`.
- Test: `engine/tests/test_font_raster.c`.
- Test: `engine/tests/test_rhi_capabilities.c` near the descriptor-default contract.

**Interfaces:**
- Consumes: existing `FONT_BLSRC_*`, `FONT_BLDST_*`, `RHIPipelineDesc`, and each backend's native blend enum.
- Produces:
  ```c
  typedef enum RHIBlendFactor {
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
  } RHIBlendFactor;

  static inline bool rhi_blend_factor_valid(u32 value) {
      return value <= (u32)RHI_BLEND_ONE_MINUS_DST_COLOR;
  }
  ```
  `RHIPipelineDesc` gains `u32 blend_src` and `u32 blend_dst` at the end, preserving the field order of all existing members.

- [ ] **Step 1: Make the unsupported CPU blend case fail and pin the enum boundary**

In `test_font_raster.c` `blend_modes`, retain the preceding additive and zero checks. After the full-coverage source-colored quad over a 150-valued destination, change the `FONT_BLSRC_DSTCOL` expectation from 150 to the independently derived 147:

```c
/* 100 * (150 / 255) + 150 * (100 / 255) = 147.058..., rounded to 147. */
ASSERT_EQ(pixels[0], 147u);
```

Add to the descriptor-default test: `RHI_BLEND_DEFAULT` is valid, every factor through `RHI_BLEND_ONE_MINUS_DST_COLOR` is valid, and `(RHI_BLEND_ONE_MINUS_DST_COLOR + 1)` is invalid. Run `test_font_raster` and `test_rhi_capabilities`. The CPU case must fail before the implementation; the enum/helper may fail to compile first, which is also valid RED.

- [ ] **Step 2: Implement factor mapping in RHI and the CPU raster**

Add the enum, descriptor fields and inline validation. At the start of each backend's pipeline creation, reject invalid source or destination factors with `RHI_HANDLE_NULL`. Map `RHI_BLEND_DEFAULT` separately per argument to the old `SRC_ALPHA` or `ONE_MINUS_SRC_ALPHA` default; map all other values to the native ZERO/ONE/SRC_ALPHA/ONE_MINUS_SRC_ALPHA/DST_ALPHA/ONE_MINUS_DST_ALPHA/SRC_COLOR/ONE_MINUS_SRC_COLOR/DST_COLOR/ONE_MINUS_DST_COLOR constants for both color and alpha.

In `rhi_gl.c`, store both factors in `GLPipelineData` and use them in the `glBlendFunc` / `glBlendFunci(0, ...)` paths. In `rhi_vk.c`, fill all four factor fields of the attachment. In `rhi_metal.m`, fill the RGB and alpha factors. In `rhi_d3d12.c`, fill `SrcBlend`, `DestBlend`, `SrcBlendAlpha` and `DestBlendAlpha`. Preserve `alpha_blend_color_only` behavior exactly.

Change the raster factor helper to receive source color, destination color, source alpha and destination alpha. Return these factors for the existing modes:

```c
ZERO -> 0; ONE -> 1;
SRCALPHA -> source_alpha;
ONEMINUSSRCALPHA -> 1 - source_alpha;
DSTALPHA -> destination_alpha;
ONEMINUSDSTALPHA -> 1 - destination_alpha;
DSTCOL (source) -> destination_color;
ONEMINUSDSTCOL (source) -> 1 - destination_color;
SRCCOL (destination) -> source_color;
ONEMINUSSRCCOL (destination) -> 1 - source_color;
```

Use those factors in the existing `q-channel * fs + destination-channel * fd` and `source_alpha * fs + destination_alpha * fd` equations. Unknown values still return -1 and skip as before.

- [ ] **Step 3: Verify CPU/default behavior and commit**

Run `test_font_raster` and `test_rhi_capabilities` normally and with ASan+UBSan. The font test remains 3/3; it now verifies the formerly unsupported color factor with an independent expected value. Run the existing `test_vulkan` and `test_rhi_runtime_select` to cover the unchanged default blend behavior, then commit with `rhi: support configurable blend factors`.

### Task 2: Direct `FontGpu` resource and draw path

**Files:**
- Create: `engine/src/ui/font_gpu.h` and `engine/src/ui/font_gpu.c`.
- Modify: `engine/CMakeLists.txt` near `test_font_gpu` at lines 4042–4054.
- Test: `engine/tests/test_font_gpu.c`.

**Interfaces:**
- Consumes: `FontQuad`, `RHIBlendFactor`, `font.vert` / `font.frag`, and the caller's live target/command buffer.
- Produces:
  ```c
  typedef struct FontGpu {
      RHIDevice *device;
      RHIShader vertex_shader, fragment_shader;
      RHIPipeline pipelines[64];
      RHITexture texture;
      RHISampler sampler;
      RHIBuffer vertex_buffer;
      usize vertex_capacity;
      u8 *rgba;
      usize rgba_size;
      u32 texture_width, texture_height;
  } FontGpu;

  bool font_gpu_init(FontGpu *gpu, RHIDevice *device);
  bool font_gpu_draw(FontGpu *gpu, RHICmdBuffer *cmd,
                     const u8 *coverage, u32 texture_width, u32 texture_height,
                     const FontQuad *quads, u32 quad_count,
                     u32 viewport_width, u32 viewport_height);
  void font_gpu_destroy(FontGpu *gpu);
  ```

- [ ] **Step 1: Add the direct-font failing test**

Add `direct_font_quads_sample_the_cache_on_gpu` to `test_font_gpu.c` and register it in `main`. Reuse the same bitmap-font/cache/layout state as `cpu_text`: pre-cache "Hi", obtain the real `FontQuad` array, and keep the 128×64 one-byte coverage texture. Use the existing `cpu_text` result as the independent image. Create a 64×32 offscreen FBO and `FontGpu`, call `font_gpu_draw` with the coverage and quads, read the result back, and require at least 20 lit pixels and RGB `max_diff <= 2` with the existing bottom-row-first comparison. The old image-upload test must remain intact.

Add `src/ui/font_gpu.c` to the `test_font_gpu` source list. Run `make -C build-predict -j16 test_font_gpu` before creating the header/API and observe the missing-file failure.

- [ ] **Step 2: Implement resource ownership and validation**

Implement `font_gpu_init` with zeroed ownership and a nearest sampler. `font_gpu_destroy` releases all 64 pipelines, both shaders, texture, sampler, VBO and expanded RGBA allocation; it does not destroy the borrowed device or command buffer.

`font_gpu_draw` rejects null GPU/cmd, zero dimensions, missing coverage/quads and any non-finite quad position/UV. A zero quad count succeeds without touching the texture or shader files. Source flags are 1..8 and destination flags are 0x10..0x80 in steps of 0x10. The pipeline index is:

```c
index = (quad->blend_src - 1) * 8 + ((quad->blend_dst >> 4) - 1);
```

Map `FONT_BLSRC_DSTCOL`/`ONEMINUSDSTCOL` to `RHI_BLEND_DST_COLOR`/`RHI_BLEND_ONE_MINUS_DST_COLOR`, `FONT_BLDST_SRCCOL`/`ONEMINUSSRCCOL` to `RHI_BLEND_SRC_COLOR`/`RHI_BLEND_ONE_MINUS_SRC_COLOR`, and the remaining source/destination values to their matching `RHIBlendFactor`. Unknown values return false.

Create the coverage expansion and texture on first use or when dimensions change. On later same-size draws, upload the changed coverage with `rhi_texture_upload_mip`. `R=G=B=255` and `A=coverage` is mandatory because the existing `font.frag` reads `.a`.

Load vertex/fragment shaders once with `shader_variant_path` for the current capabilities. On first use of a blend index, create a pipeline with `vertex_stride=sizeof(FontGpuVertex)`, `uses_textures=true`, `depth_write_disable=true`, `disable_culling=true`, `alpha_blend=true`, `font_vertex=true`, and the pair's `blend_src`/`blend_dst`. Keep the shaders alive for every pipeline. All required pipelines must exist before drawing anything.

- [ ] **Step 3: Upload and draw the quads, then run the real GPU test**

Encode two triangles as `(x0,y0,u0,v0)`, `(x1,y0,u1,v0)`, `(x0,y1,u0,v1)`, `(x1,y0,u1,v0)`, `(x1,y1,u1,v1)`, `(x0,y1,u0,v1)`. `FontGpuVertex` contains eight floats `(x,y,u,v,r,g,b,a)`; colors are divided by 255 and positions converted by the global constraint formula. Group only consecutive matching blend pairs.

Grow the VBO to at least `quad_count * 6 * sizeof(FontGpuVertex)`. For each consecutive run, upload its six-vertex records at `first_quad * 6 * sizeof(FontGpuVertex)` using `rhi_buffer_update_region`. After every upload is complete, for each run bind its pipeline, atlas texture and VBO byte offset, then issue `rhi_cmd_draw_base(cmd, run_quad_count * 6, 1, 0)`. Do not overwrite one VBO between draw calls.

Run the test from the shader root:

```bash
cmake --build build-predict -j16 --target test_font_gpu
cmake -E chdir engine ../build-predict/test_font_gpu
BREAK_RHI_BACKEND=opengl cmake -E chdir engine ../build-predict/test_font_gpu
```

Expected: the old image test and the new direct test pass on the real available Vulkan and OpenGL devices. Commit with `font: draw glyph quads on gpu`.

### Task 3: Full blend matrix, mutation checks, and delivery

**Files:**
- Test: `engine/tests/test_font_gpu.c` (adds one blend-matrix test).
- Modify: `docs/design/font_layout.md`, `docs/cross_engine/missing_capabilities.md`, and `docs/Implementation_Status.md`.

**Interfaces:**
- Consumes: the direct `font_gpu_draw` API and the updated CPU raster.
- Produces: direct-GPU evidence for all 64 blend combinations; no new public API.

- [ ] **Step 1: Add the full 64-case comparison**

Add `font_gpu_supports_all_pass_blend_factors`. Use a 1×1 coverage texel of 128 and one full rectangle (for example `(1,2)-(9,10)`) with color `(200,150,100,128)`. For every source flag 1..8 and destination flag 0x10..0x80 step 0x10:

1. Initialize CPU pixels to `(20,40,60,80)` and call `font_raster_quads` with the synthetic quad.
2. Clear the 64×32 FBO to the same UNORM color and call `font_gpu_draw` with the same quad, then read back.
3. Compare RGB and alpha with the CPU expectation, using the same top-left/bottom-row convention. Require `max_diff <= 2` for every channel.

This covers 64 real pipeline combinations and ensures color and alpha blend mappings, source/destination-color modes and destination-alpha behavior are exercised. The original direct-font test must remain to cover actual glyph UVs and the cache layout.

- [ ] **Step 2: Verify matrix behavior and a targeted mutation**

Run the complete `test_font_gpu` normally on Vulkan and OpenGL, and under ASan+UBSan with `detect_leaks=0` only for the system-driver GPU run (do not disable leak detection for the ordinary CPU tests). Expect 3/3 on each real backend.

Temporarily change one destination-color mapping to source-alpha. The corresponding matrix case must fail. Restore the exact mapping and rerun green. Also check that a rejected out-of-range factor returns `RHI_HANDLE_NULL` through the new validation helper rather than silently selecting a blend mode. Commit with `font: cover all glyph blend modes`.

- [ ] **Step 3: Document and run complete verification**

Update the font design/status documents with direct texture sampling, resource ownership, all factor combinations, ordering, real devices and readback differences. Explicitly preserve the CPU path and the limited platform scope.

Commit implementation first, then run `cmake --build build-predict -j16` and `ctest --test-dir build-predict --output-on-failure -j16`. Investigate actual failures rather than assuming that a previous network or naming issue is the same one.

- [ ] **Step 4: Independent review, final contracts, and push**

Request a read-only reviewer for the blend maps, validation/resource cleanup, texture orientation, vertex layout/order and CPU/GPU evidence. Add failing regressions for every Critical or Important finding and rerun the appropriate tests. Record actual full-suite and review outcomes, run the archive/naming/source-encoding contracts on the final HEAD, fetch/rebase if needed, then `git push origin master`. Confirm clean status and equal local/remote SHAs. Do not claim the overall CryENGINE goal or unrun platform/device acceptance is complete.

# Vulkan backend: handoff (2026-12-15)

This is the state of the HPL2 OpenGL-to-Vulkan port for whoever continues it.

## Hard rules (from the user)

- **Never launch or run the game** (Amnesia.exe). Another job uses this PC (Cube World recording). Nothing may take the foreground. Test windows must stay hidden (`WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW`, never shown).
- Keep all files on the C: drive. Nothing goes on F:.
- Commit each finished, building milestone on `master` and push to `origin` (https://github.com/DieuDeGlace/AmnesiaTheDarkDescent).
  - The commit message ends with `Co-Authored-By: <model> <noreply@anthropic.com>`.
  - Write the message to a file without a BOM: `[IO.File]::WriteAllText(path, text, (New-Object Text.UTF8Encoding($false)))`, then `git commit -q -F file`.
- Never commit Frictional's game shader files (the Steam game folder is read-only data).
- Do not commit code that does not build.
- Stop and report when the only step left is running the game in person.

## Paths and build

- Repo: `C:\Users\DieuDeGlace\Documents\Amnesia-Vulkan-Tests\AmnesiaTheDarkDescent`
- Build: `C:\Users\DieuDeGlace\Documents\Amnesia-Vulkan-Tests\build_win64` (VS 2022, vcpkg, cmake at `C:\Tools\cmake-3.28.1-windows-x86_64\bin\cmake.exe`)
- Vulkan SDK: `C:\VulkanSDK\1.4.363.1` (shaderc via `shaderc_shared.lib`; the runtime needs `shaderc_shared.dll`). VMA 3.5 is at `vma/vk_mem_alloc.h`.
- CMake globs `HPL2/core/{include,sources}/impl/vulkan`. **Reconfigure** after adding files.
- New files start with the GPL header comment copied from any HPL2 .cpp, and use CRLF line endings without BOM.
- Tests (`HPL2/tests/Vulkan/*`, registered in `HPL2/tests/CMakeLists.txt`): VulkanDeviceTest, VulkanShaderTranslatorTest, VulkanSwapChainTest, VulkanRenderTest.
  - Exes are in `build_win64\HPL2\core\tests\Release\`.
  - Before running them: `$env:PATH = "C:\VulkanSDK\1.4.363.1\Bin;<build>\amnesia\src\game\Release;C:\vcpkg\installed\x64-windows\bin;$env:PATH"`.
- Code style: tabs, Hungarian prefixes (`m`, `ml`, `mv`, `mb`, `mp`, `a`, `al`, `av`...), `//-----` section dividers, CRLF, UTF-8 without BOM.

## Done and pushed

- `94b03aa`: device, VMA allocator, frame loop
- `5c8a607`: GLSL 1.20 to GLSL 4.50 shader translator and shaderc compiler with a disk cache. On all game shaders, 0 real translator failures.
- `2fa3e25`: swap chain, plus device features (push descriptors, anisotropy, and others)

## Done and pushed (renderer classes milestone, `fd748c1`)

Built, tested and committed:

| File | What it is |
|---|---|
| `VulkanDevice.h/.cpp` | Deferred delete queue per frame (`DeferDelete`, `RunDeletes`), several submits per frame (`SubmitFramePart`, `FlushFrame`), `CreateMappedBuffer`, `AddFullBarrier`, `hostQueryReset`, `occlusionQueryPrecise`, `shaderDemoteToHelperInvocation` (required by shaderc output) |
| `VulkanShaderTranslator.h/.cpp` | Sampler bindings: fragment 100..115, vertex 116..119 |
| `LowLevelGraphicsVulkan.h/.cpp` | `iLowLevelGraphics` implementation: init (SDL window + HWND surface, or `InitOffscreen`), state, pipelines keyed by a memcmp struct with everything else dynamic, push descriptors, ring buffer with overflow blocks, immediate mode, batches, fixed-function shader generator, copies, present with a vertical-flip blit, occlusion query pools |
| `VulkanTexture.h/.cpp` | `iTexture`: format table with swizzles and conversions, uploads, blit mipmaps, sampler key, attachment views |
| `VulkanGpuProgram.h/.cpp` | `cVulkanShader` (translate + compile) and `cVulkanProgram` (CPU uniform blocks, sampler-to-unit map, vertex recompile for missing varyings) |
| `VulkanVertexBuffer.h/.cpp` | Subclass of `iVertexBufferOpenGL`. Static buffers live on the GPU; dynamic ones go through the ring. Quads and line loops are converted. |
| `VulkanFrameBuffer.h/.cpp` | Framebuffer and depth-stencil buffer, per-framebuffer draw targets, GL attachment quirks |
| `VulkanOcclusionQuery.h/.cpp` | Uses a slot in the per-frame pool. `FetchResults` never waits for the GPU. It submits by itself only if polled many times without a `FlushRendering`. |
| `HPL2/tests/Vulkan/VulkanRenderTest.cpp` | Offscreen render test, see `docs/VULKAN_BACKEND.md` for what it covers |

Build fixes made during this milestone:
- `VulkanVertexBuffer.cpp`: `mVertexBufferType` -> `mType` in `CreateDataCopy`.
- `VulkanDevice.cpp`: enable `features13.shaderDemoteToHelperInvocation`.

## Backend switch (committed after the renderer milestone)

- `main_settings.cfg` `[Graphics] Renderer = "OpenGL" | "Vulkan"` (default `OpenGL`).
- `LuxBase.cpp` reads the setting and selects `eHplAPI_Vulkan` / `eHplAPI_OpenGL`.
- `EngineTypes.h` adds `eHplAPI_Vulkan`; `Engine.cpp` passes it through to `cSDLEngineSetup`.
- `SDLEngineSetup.h/.cpp`: constructor takes `eHplAPI aRendererAPI`, creates
  `cLowLevelGraphicsVulkan` when `HPL2_VULKAN` and Vulkan is selected.
- `amnesia/src/game/CMakeLists.txt`: Windows post-build copies `shaderc_shared.dll` next to
  `Amnesia.exe` when `HPL2_VULKAN` is on.
- The shader cache directory is `vulkan_shader_cache` (set in `LowLevelGraphicsVulkan::Init`).

## Test status

- `VulkanDeviceTest`: PASS, 0 validation errors.
- `VulkanSwapChainTest`: PASS, 0 validation errors.
- `VulkanRenderTest`: PASS, 0 validation errors. It now also covers `CreateCopy` on a vertex buffer
  (hardware and software), the cause of the first in-game startup crash (`VULKAN_CRASH_HANDOFF.md`).
- `VulkanComputeTest`: PASS, 0 validation errors. Covers `cVulkanCompute` (GLSL 450 compute shader via
  shaderc, push descriptors, push constants, dispatch, storage-buffer readback) and prints whether
  the device has hardware ray query.
- `VulkanLightingTest`: PASS, 0 validation errors. Covers `cVulkanLighting`: per-frame light packet
  buffer, capacity clamp, frame view/projection data and G-buffer hook storage.
- `VulkanRayTraceTest`: PASS, 0 validation errors. Covers `cVulkanBvh` (builder + CPU reference),
  the software traversal compute shader and the hardware ray-query path (`cVulkanAccelStructure`)
  on the same scene and rays.
- `VulkanGiTest`: PASS, 0 validation errors. Covers the M3a GI passes: probe update (software BVH
  and hardware ray query agree on a floor + point light scene, lit probes above the floor, dark
  below), dynamic geometry, the hardware-filtered probe textures, the half-res gather and bilateral
  upsample.
- `VulkanPointShadowTest`: PASS, 0 validation errors. Covers both the hardware ray query direct
  point shadow pass and the software BVH mask + shade fallback: contribution added when visible,
  blocked with a dynamic occluder (TLAS / dynamic BVH buffers), restored when removed.
- `VulkanShaderTranslatorTest`: 114/127 compile (it still exits with 0, read the count). The 13 are preprocessor
  variants of game shaders that reference undeclared local variables. The test enables defines one at a
  time, so a variant that lacks a required base define (for example `deferred_light_frag.glsl`
  with none of `Deferred_32bit` / `Deferred_64bit`, leaving `vPos` undeclared) is not valid GLSL.
- In the running game: the first startup crash (during renderer setup, a NULL GLEW call through
  `iVertexBufferOpenGL::CreateCopy`) is fixed; see `VULKAN_CRASH_HANDOFF.md`. With Vulkan the game
  reaches the main menu and starts loading a new game. Starting a new game then hit an AngelScript
  2.37 error (`Not a valid reference` in map scripts) from bare `string&` parameters in
  `LuxScriptHandler.cpp`; they are now `string &in` like all the other script functions. The rest of
  gameplay is still untested.

## Key design decisions (keep these consistent)

- **Row order matches GL.** The image memory layout is identical to GL's, so viewport, scissor and copy numbers are the GL numbers. Only the present blit flips.
  - Because of this, the triangle winding flips: `SetCullMode(Clockwise)` maps to `VK_FRONT_FACE_CLOCKWISE`, otherwise `COUNTER_CLOCKWISE`. `VulkanRenderTest` checks both modes with both windings.
- **Depth:** the vertex wrapper converts GL depth to Vulkan depth with `z = (z + w) * 0.5`. The order is the same as in OpenGL.
- **Images and barriers:** every image stays in `VK_IMAGE_LAYOUT_GENERAL`. A global memory barrier (`FullBarrier`) runs after each rendering end and after each transfer. `FullBarrier` must never be called while dynamic rendering is active, so call `EndRendering()` first.
- **Rendering and clears:** rendering starts lazily with LOAD/STORE. Clears use `vkCmdClearAttachments` and respect the write masks and the scissor.
- **Matrices:** the HPL `cMatrixf.v` (rows first) is written into `row_major` std140 blocks. The built-ins are filled in `WriteBuiltins` at draw time.
- **Submits:** `FlushRendering` (glFlush) submits what is recorded without waiting, so occlusion query results come in while the CPU goes on. `FlushAndWait` is only for readbacks and starts over with the frame's ring buffer.
- **State caching:** the pipeline is only bound when it changes, and dynamic state is only set when a state setter, the render target or the command buffer changed (`mbDynamicStateDirty`). A new setter for dynamic state must set that flag.
- **Missing vertex attributes** come from a 144-byte stride-0 block of current values (current color, current texcoords).

## Next steps

1. Test in the game: set `Renderer = "Vulkan"` in the `[Graphics]` section of `main_settings.cfg`. The user does this themselves.
   - Set the environment variable `HPL_VULKAN_VALIDATION=1` to get validation messages in the log.
2. Compare with OpenGL: main menu, then each map.

Lighting: see `docs/LIGHTING_PLAN.md`. M1 is in: `cVulkanDevice` detects and enables hardware ray
query when available (`GetRayQuerySupported()`), `cVulkanCompute` gives engine-owned GLSL 450
compute pipelines, and `cVulkanLighting` collects per-frame light packets plus the G-buffer/camera
hook from `cRendererDeferred` (`iLowLevelGraphics::GetLighting`; NULL on OpenGL). M2a is in: static
BVH builder, software traversal compute shader and hardware ray-query acceleration structures, all
tested against a CPU reference. M2b is in: `cRendererDeferred::BuildLightingGeometry` collects the
visible static submesh triangles of the world (static container, world-transformed) once per world
change and `cVulkanLighting::SetStaticGeometry` builds/uploads the BVH nodes and triangles and the
acceleration structures; it logs `Lighting static geometry: ...` on map load. M3a is in: after direct
light accumulation `cVulkanLighting::RenderFrame` ends dynamic rendering, updates a camera-centered
world-space irradiance probe grid (SH L1, hardware ray query when available else software BVH),
then gathers the probe field into the accumulation RGBA8 buffer in compute. It needs the 32-bit
RGBA G-buffer/accumulation buffers (the default) and logs `Lighting GI compute ready: ... (grid ..,
.. rays, update 1/..)` at startup. Bounce shading tests up to two strongest shadow-casting lights
per hit, handles box lights inside their volume and uses per-triangle albedo from the average
diffuse texture color. Probe updates are amortized (a slice per frame; full refresh when the world
or grid origin changes); `HPL_LIGHTING_QUALITY=low|medium|high` selects the preset. Dynamic
submeshes are collected from the dynamic container every 4th frame into a second BVH and a
two-instance TLAS (static custom index 0, dynamic 1), so moving objects occlude and bounce GI in
both traversal paths. Probe SH data is also stored in four hardware-filtered RGBA16F 3D textures:
the gather runs at reduced resolution (1/4 low, 1/2 medium, 1/1 high) using four trilinear
texture fetches, then a depth-aware joint bilateral upsample adds the indirect result to the
accumulation buffer. Shadows: the original raster shadow maps stay for spot lights; the nearest
point lights within 18 m with the default falloff and no gobo (candles/torches) are taken over from
the raster deferred pass (max 8 per main view) and rendered with ray traced shadows into the
accumulation buffer; `PlayerDarknessAmbient` is excluded. With hardware ray query the shadow ray is
traced in a compute pass; otherwise (or with `HPL_POINT_SHADOWS=sw`) a reduced-resolution software
BVH shadow mask is traced and bilinearly filtered during full-res shading. Gameplay lighting and
the sanity system must stay untouched (see the lighting plan).

Fixed: the default game config uses 3 G-buffer targets (`NumOfGBufferTextures=3`), where specular is
packed in normal/depth alpha and the 4th G-buffer texture is never created. `GetBufferTexture` now
returns NULL past the created count (and `mpGBufferTexture` is zero-initialized), and the point
shadow shaders pick specular from GB3 or the packed alpha path via a push constant flag. This
fixes the startup crash (`mpGBufferTextures[3]` was uninitialized memory).

## Known gaps and risks

- Clearing with a partial color write mask clears all channels (a warning is logged once).
- A framebuffer with separate depth and stencil attachments drops the stencil (Vulkan needs the same view for both).
- Multisampling is not supported (the caps report 0).
- `SetTextureEnv` and texture combiners do nothing. The fixed-function path is vertex color multiplied by each bound texture.
- Only one texture matrix is kept, and it is applied to unit 0.
- Only 4 clip planes reach shaders.
- All textures and uniforms are pushed again for each draw.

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
- Helper script: `C:\Users\DieuDeGlace\AppData\Local\Temp\claude\s\550075678903\scratchpad\vkbuild.ps1`.
  - Parameters: `-Targets <names>`, `-Configure`.
  - It replaces the `/*LICENSE*/` first line of new files with the GPL header from `scratchpad\license_header.txt`, normalizes CRLF, builds, and prints `BUILD <t> EXIT=n`.
  - The scratchpad may have been cleared. If so, recreate the header by copying the top comment of any HPL2 .cpp.
- Tests (`HPL2/tests/Vulkan/*`, registered in `HPL2/tests/CMakeLists.txt`): VulkanDeviceTest, VulkanShaderTranslatorTest, VulkanSwapChainTest.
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
| `VulkanDevice.h/.cpp` | Deferred delete queue per frame (`DeferDelete`, `RunDeletes`), `GetSubmitCount`, `IsFrameStarted`, `ClearFrames()`, `occlusionQueryPrecise`, `shaderDemoteToHelperInvocation` (required by shaderc output) |
| `VulkanShaderTranslator.h/.cpp` | Sampler bindings: fragment 100..115, vertex 116..119 |
| `LowLevelGraphicsVulkan.h/.cpp` | `iLowLevelGraphics` implementation: init (SDL window + HWND surface, or `InitOffscreen`), state, pipelines keyed by a memcmp struct with everything else dynamic, push descriptors, ring buffer with overflow blocks, immediate mode, batches, fixed-function shader generator, copies, present with a vertical-flip blit, occlusion query pools |
| `VulkanTexture.h/.cpp` | `iTexture`: format table with swizzles and conversions, uploads, blit mipmaps, sampler key, attachment views |
| `VulkanGpuProgram.h/.cpp` | `cVulkanShader` (translate + compile) and `cVulkanProgram` (CPU uniform blocks, sampler-to-unit map, vertex recompile for missing varyings) |
| `VulkanVertexBuffer.h/.cpp` | Subclass of `iVertexBufferOpenGL`. Static buffers live on the GPU; dynamic ones go through the ring. Quads and line loops are converted. |
| `VulkanFrameBuffer.h/.cpp` | Framebuffer and depth-stencil buffer, per-framebuffer draw targets, GL attachment quirks |
| `VulkanOcclusionQuery.h/.cpp` | Uses a slot in the per-frame pool. `FetchResults` flushes the frame first if the query has not been submitted yet. |
| `HPL2/tests/Vulkan/VulkanRenderTest.cpp` | Offscreen render test: clear color, fixed-function triangle with ortho, culling/winding (both cull modes), texture sampling, render-to-texture + sample, occlusion query (visible/hidden), depth test, stencil test. All pass with 0 validation errors. |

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
- `VulkanRenderTest`: PASS, 0 validation errors.
- `VulkanShaderTranslatorTest`: 114/127 compile. The 13 failures are preprocessor variants of
  game shaders that reference undeclared local variables. The test enables defines one at a
  time, so a variant that lacks a required base define (for example `deferred_light_frag.glsl`
  with none of `Deferred_32bit` / `Deferred_64bit`, leaving `vPos` undeclared) is not valid
  GLSL. Those are game shader variant issues, not translator failures; the variants the game
  actually uses compile.

## Depth note

The translator converts GL clip depth with `gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5`.
With the engine's ortho projection (`GetOrthoMatrix(0, w, h, 0, -1, 1)`), larger eye-space z
values map to smaller Vulkan depth values, i.e. they are closer in a depth test. The render
test order and a comment in `VulkanRenderTest.cpp` account for this.

## Key design decisions (keep these consistent)

- **Row order matches GL.** The image memory layout is identical to GL's, so viewport, scissor and copy numbers are the GL numbers. Only the present blit flips.
  - Because of this, the triangle winding flips: `SetCullMode(Clockwise)` maps to `VK_FRONT_FACE_CLOCKWISE`, otherwise `COUNTER_CLOCKWISE`. **Not yet verified by a test.**
- **Depth:** the vertex wrapper converts GL depth to Vulkan depth with `z = (z + w) * 0.5`.
- **Images and barriers:** every image stays in `VK_IMAGE_LAYOUT_GENERAL`. A global memory barrier (`FullBarrier`) runs after each rendering end and after each transfer. `FullBarrier` must never be called while dynamic rendering is active, so call `EndRendering()` first.
- **Rendering and clears:** rendering starts lazily with LOAD/STORE. Clears use `vkCmdClearAttachments` and respect the write masks and the scissor.
- **Matrices:** the HPL `cMatrixf.v` (rows first) is written into `row_major` std140 blocks. The built-ins are filled in `WriteBuiltins` at draw time.
- **Missing vertex attributes** come from a 144-byte stride-0 block of current values (current color, current texcoords).

## Next steps

1. Reconfigure and build `HPL2` core plus the tests. Fix compile errors.
   - Likely spots: missing includes, `cVector2l` vs `cVector3l` use, `k2Pif`, `cMath::Max/Min` on ints, `iTexture::GetWidth`, `SDL_SysWMinfo` include path.
2. Re-run VulkanDeviceTest, VulkanSwapChainTest and VulkanShaderTranslatorTest. All must pass with 0 validation errors.
3. Write `HPL2/tests/Vulkan/VulkanRenderTest.cpp` and register it in the tests' CMakeLists. Use `InitOffscreen(w, h, true)` and `ReadBackBuffer`, and assert pixels plus 0 validation errors for:
   - clear color
   - a fixed-function triangle with an ortho projection
   - culling and winding (both `SetCullMode` values)
   - texture sampling
   - render to texture through a framebuffer, then sample it
   - an occlusion query on visible and hidden geometry
   - a translated GLSL program with uniforms
   - depth test and stencil
4. Commit and push ("Vulkan backend: renderer classes").
5. Add a backend switch, defaulting to OpenGL:
   - `main_settings.cfg` setting (for example `Graphics.Renderer="OpenGL"|"Vulkan"`)
   - wire it in `HPL2/core/sources/impl/SDLEngineSetup.cpp` around line 118, where `cLowLevelGraphicsSDL` is created
   - the shader cache goes in `vulkan_shader_cache`
6. Ship `shaderc_shared.dll` next to `Amnesia.exe` with the build or drop-in.
7. Update `docs/VULKAN_BACKEND.md`. Commit and push.
8. Stop and report: only testing in the game remains, and the user does that themselves.

Later goals, not started: point-light shadows, a hybrid ray-traced lighting option, a Remastered shader patch.

## Known gaps and risks

- Clearing with a partial color write mask clears all channels (a warning is logged once).
- A framebuffer with separate depth and stencil attachments drops the stencil (Vulkan needs the same view for both).
- Multisampling is not supported (the caps report 0).
- `SetTextureEnv` and texture combiners do nothing. The fixed-function path is vertex color multiplied by each bound texture.
- Only one texture matrix is kept, and it is applied to unit 0.
- Only 4 clip planes reach shaders.
- The pipeline is rebound and all dynamic state is set on every draw. This is correct, but leaves room to optimize later.

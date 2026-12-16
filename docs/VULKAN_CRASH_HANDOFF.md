# Vulkan startup crash: handoff (2026-12-15)

Task: find and fix a crash when the game starts with `Renderer="Vulkan"`.
Read `VULKAN_HANDOFF.md` first for the rules, paths, build and code style.

## Status: fixed

## What happened

The user started the game with Vulkan (build of commit `be13ab6`) at 20:23. It crashed within seconds.

- `Documents\Amnesia\Main\hpl.log` ended with these lines, with no error or warning:
  - `Vulkan device: AMD Radeon PRO W6600`, API 1.4.315
  - `Vulkan swap chain: 1920x1080, 3 images, vsync`
- Windows event: `c0000005`, faulting module `unknown`, fault offset `0`, BEX64 with P9 = `8` (execute).
  **This is a call through a NULL function pointer**, not a bad data read.
- `vulkan_shader_cache` in the game folder had 3 files, all written at 20:23:54. The crash event is at 20:23:55.
- The installed exe and DLLs had the same hashes as the build output.
- The run before it, with OpenGL, wrote `main_settings.cfg`. The game does that when it exits normally.

## Root cause

`cVulkanVertexBuffer` derives from `iVertexBufferOpenGL`, and only overrode `CreateDataCopy`.
But `iVertexBufferOpenGL::CreateCopy` does **not** call `CreateDataCopy`; it directly creates a
`cVertexBufferOGL_VBO` (or `cVertexBufferOGL_Array` when the type is software) and calls
`Compile(0)`. That calls `cVertexBufferOGL_VBO::CompileSpecific()`, which calls the GLEW
functions `glGenBuffersARB` / `glBindBufferARB` / `glBufferDataARB`. GLEW function pointers are
NULL without an OpenGL context, so the call jumps to address 0 -> `c0000005` execute at 0.

Why it crashed at that point in startup:

1. `cGraphics::Init` calls `CheckFeatureSupport()`, which compiles `_test_array_support_frag.glsl`
   (1 cache file).
2. It then constructs `cRendererDeferred`. The base `iRenderer` constructor creates the `DepthOnly`
   program (`deferred_base_vtx.glsl` + `deferred_depthonly_frag.glsl`, 2 cache files), then calls
   `LoadVertexBufferFromMesh("core_box.dae", ...)`.
3. `cMeshManager::CreateVertexBufferFromMesh` copies the mesh vertex buffer with
   `CreateCopy(eVertexBufferType_Hardware, eVertexBufferUsageType_Static, ...)` - the crash.

The 3 cache files (1 vertex + 2 fragment) match step 1 and 2 exactly, and the crash comes before
`Adding engine materials` (and before the deferred renderer's `Setting up G-Bugger` log).

The same path is used by map loading (`SubMeshEntity.cpp`, `MeshCreator.cpp`, `DecalCreator.cpp`,
`WorldLoaderHplMap.cpp`), so every `CreateCopy` call on a Vulkan vertex buffer was affected.

## Fix

- `HPL2/core/include/impl/vulkan/VulkanVertexBuffer.h` and
  `HPL2/core/sources/impl/vulkan/VulkanVertexBuffer.cpp`: add a `cVulkanVertexBuffer::CreateCopy`
  override. It is the same as the OpenGL version, but makes a `cVulkanVertexBuffer` of the requested
  type and usage.

Checked that no other Vulkan class derives from an OpenGL class: `cVulkanTexture`,
`cVulkanProgram`, `cVulkanShader`, `cVulkanFrameBuffer`, `cVulkanOcclusionQuery` and
`cVulkanDepthStencilBuffer` all derive from the `i*` interfaces. The GL backend classes are only
constructed in `LowLevelGraphicsSDL.cpp`, which the Vulkan backend replaces.

## Regression test

`HPL2/tests/Vulkan/VulkanRenderTest.cpp`: `TestVertexBufferCopy()` creates a quad buffer and
copies it with `CreateCopy` for both `eVertexBufferType_Hardware` and `eVertexBufferType_Software`,
checks that the copies draw the same pixels, keep the size and type, only have the wanted elements,
and that changing the copy does not change the source.

Before the fix, the new test crashed with `0xC0000005` exactly like the game. After the fix:

- `VulkanRenderTest`: PASS, 0 validation errors
- `VulkanDeviceTest`: PASS, 0 validation errors
- `VulkanSwapChainTest`: PASS, 0 validation errors
- `VulkanShaderTranslatorTest`: 114/127 variants (unchanged)

## Next step for the user

The user tests in the game (do not start the game yourself):

1. Copy `Amnesia.exe` and `shaderc_shared.dll` from
   `build_win64\amnesia\src\game\Release\` into
   `C:\Program Files (x86)\Steam\steamapps\common\Amnesia The Dark Descent\`.
   The x64 DLLs from the earlier setup are unchanged.
2. Keep `Renderer="Vulkan"` in the `<Graphics ... />` line of `Documents\Amnesia\Main\main_settings.cfg`.
3. Run the game. If it crashes, share the new `hpl.log` (set `HPL_VULKAN_VALIDATION=1` for
   validation messages in the log).

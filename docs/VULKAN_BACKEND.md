# Vulkan Backend Plan

Goal: a second graphics backend, `cLowLevelGraphicsVulkan`, next to the original OpenGL one
(`cLowLevelGraphicsSDL`). The renderer above it (deferred renderer, post effects, GUI) stays
the same, so gameplay is untouched. The OpenGL backend stays as the fallback.

## Why it fits

All OpenGL calls are inside `HPL2/core/sources/impl/`. Nothing else in the engine or game
calls OpenGL, it all goes through these interfaces:

| Interface | Pure virtuals | OpenGL implementation | GL calls |
|-----------|---------------|------------------------|----------|
| `iLowLevelGraphics` | 98 | `LowLevelGraphicsSDL.cpp` | 320 |
| `iTexture` | 22 | `SDLTexture.cpp` | 89 |
| `iVertexBuffer` | 26 | `VertexBufferOGL_VBO.cpp`, `VertexBufferOGL_Array.cpp` | 88 |
| `iGpuProgram` / `iGpuShader` | 17 | `GLSLProgram.cpp`, `GLSLShader.cpp` | 32 |
| `iFrameBuffer` | 9 | `FrameBufferGL.cpp` | 33 |
| `iOcclusionQuery` | 4 | `OcclusionQueryOGL.cpp` | 7 |

## Fixed-function use (what the backend has to emulate)

Counted outside `impl/`:

| Feature | Uses | Plan |
|---------|------|------|
| Texture combiners (`SetTextureEnv`) | 0 | Not needed |
| Matrix stack (`PushMatrix`/`PopMatrix`) | 0 | Not needed |
| Drawing with no program bound | 24 | Built-in shaders: color, texture x color, alpha tested |
| `SetMatrix` / `SetOrthoProjection` | 131 | Kept in the backend, written to a per-draw push constant / ring buffer |
| `DrawQuad` / `DrawLine` / batches | 90 | Streamed into a per-frame vertex ring buffer |
| Alpha test | 3 | Shader `discard` against a push constant reference |
| Clip planes | 9 | `gl_ClipDistance` in the vertex shaders that need it |

Because nothing above the backend needs changing, the "Phase 2" interface cleanup from the
roadmap is replaced by emulating these few things inside the Vulkan backend. This keeps the
OpenGL path exactly as it is.

## Decisions

- **Vulkan 1.3 baseline** (dynamic rendering, synchronization2, extended dynamic state).
  The engine sets state one call at a time like OpenGL; dynamic state and dynamic rendering
  map onto that without render pass objects. GPUs without 1.3 drivers use the OpenGL backend.
- **Runtime shader compilation with shaderc** (Vulkan SDK). The engine builds shader
  variants at runtime from feature flags, so not every combination is known ahead of time.
  Compiled SPIR-V is cached on disk keyed by source + defines.
- **Uniforms by reflection.** The engine sets uniforms by name/id. The backend reflects each
  program's uniform block (glslang reflection) and writes values into a per-draw ring buffer.
- **Shaders:** the GLSL 450 conversions (`shader_conversion_test`, 78/78 variants valid) are
  the Vulkan versions of `core/shaders`. They ship as game data next to the originals. Mods
  with their own shaders (Remastered) need converted copies, see the roadmap.
- **Backend choice:** a setting in `main_settings.cfg`. Default stays OpenGL until Vulkan
  reaches parity.
- **Memory:** Vulkan Memory Allocator (vcpkg `vulkan-memory-allocator`).
- **Window:** SDL2 with `SDL_WINDOW_VULKAN`; the window/input code is shared with the
  OpenGL backend.

## Milestones

Each milestone builds and is tested on its own. Tests run offscreen (no window), so they
can run without starting the game.

1. **Device and frame loop** - instance, device, queues, swapchain or offscreen target,
   per-frame command buffers and sync, clear and present.
   *Status:* done (`VulkanDevice.cpp`, `VulkanSwapChain.cpp`, `VulkanDeviceTest`, `VulkanSwapChainTest`).
2. **Resources** - vertex/index buffers, textures (2D, rect, cube, 3D, DXT compressed,
   mipmaps), samplers, upload staging.
   *Status:* done (`VulkanVertexBuffer.cpp`, `VulkanTexture.cpp`).
3. **Shaders and programs** - runtime compile, reflection, uniform setters, SPIR-V cache.
   *Status:* done (`VulkanShaderTranslator.cpp`, `VulkanShaderCompiler.cpp`, `VulkanGpuProgram.cpp`).
4. **Pipeline state** - blend/depth/stencil/cull/color mask/polygon offset as dynamic
   state, pipeline cache keyed by program + vertex layout + target formats.
   *Status:* done (`LowLevelGraphicsVulkan.cpp`).
5. **Render targets** - framebuffers, multiple render targets (G-buffer), depth/stencil,
   render-to-texture, copy to bitmap, occlusion queries.
   *Status:* done (`VulkanFrameBuffer.cpp`, `VulkanOcclusionQuery.cpp`).
6. **Immediate drawing** - quads, lines, batches, GUI, built-in fixed-function shaders.
   *Status:* done (`LowLevelGraphicsVulkan.cpp`).
7. **In-game parity** - main menu, then every map, screenshot comparison with OpenGL.
   Needs the game running.

## Backend selection

`main_settings.cfg` in the `[Graphics]` section:

```
<Graphics
    ...
    Renderer = "Vulkan"
/>
```

Default is `"OpenGL"`. The setting is read in `LuxBase.cpp` and passed through
`CreateHPLEngine(eHplAPI_...)` to `cSDLEngineSetup`, which creates either
`cLowLevelGraphicsSDL` (OpenGL) or `cLowLevelGraphicsVulkan` (Vulkan).
The compiled shader cache for the Vulkan backend lives in `vulkan_shader_cache`.

## Building and running the tests

Needs the Vulkan SDK (1.3 or newer) and `vcpkg install vulkan-memory-allocator:x64-windows`.
CMake finds the SDK through `VULKAN_SDK` or `C:/VulkanSDK/<version>`; without it the engine is
built with OpenGL only (`HPL2_VULKAN` is turned off). When `HPL2_VULKAN` is on, the Windows
build copies `shaderc_shared.dll` next to `Amnesia.exe`; `vulkan-1.dll` comes from the GPU
driver (or the Vulkan SDK `Bin` folder on `PATH`).

```
cmake --build build_win64 --config Release --target VulkanDeviceTest VulkanSwapChainTest VulkanRenderTest
```

Run the test `.exe` files with the game's DLL folder and the Vulkan SDK `Bin` folder on
`PATH`. They run with the validation layer (if the SDK is installed), print PASS/FAIL per
check and exit with 0 when everything passed. Any validation error counts as a failure.

- `VulkanDeviceTest` - device init, memory allocator, frames in flight, clear and readback.
- `VulkanSwapChainTest` - hidden window, swap chain, present, resize.
- `VulkanShaderTranslatorTest <game folder> <output folder>` - translates and compiles every
  game shader variant (writes `results.csv`).
- `VulkanRenderTest` - offscreen renderer: clear, fixed-function triangle, culling, texture
  sampling, render-to-texture, occlusion queries, depth test, stencil test.

Known notes:
- Depth convention: the translator converts GL clip depth with `z = (z + w) * 0.5`. With the
  ortho projection used by the engine, **larger eye-space z values map to smaller Vulkan depth
  values** (i.e. they are closer in a depth test). Tests account for this.
- The Vulkan device enables `shaderDemoteToHelperInvocation` (Vulkan 1.3 feature) because
  shaderc may emit that capability in translated shaders.

## After parity

After parity: point-light shadows (renderer level, shared by both backends) and the
hybrid raster/ray traced lighting on Vulkan. Sanity always uses the original gameplay light
check (`cLuxMapHelper::GetLightLevelAtPos`), never the renderer.

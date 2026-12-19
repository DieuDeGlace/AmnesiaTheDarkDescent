# Lighting plan: world-space GI with software / hardware ray tracing

Reference: OSS-Cosmic/AmnesiaTheDarkDescent ("Amnesia Redux") — studied locally, not vendored.

## Goal

Keep the existing deferred raster renderer and raster shadow maps as the lighting baseline, and
add an engine-owned world-space indirect lighting layer on top:

- **Radiance cascades / probe grid** for world-space indirect diffuse, with temporal reuse and an
  a-trous spatial filter (the "Standard" backend approach in the reference).
- **Software ray traversal** (compute shader BVH over scene triangles) on every Vulkan 1.3 GPU,
  including the minimum targets (NVIDIA Kepler, AMD GCN, Intel Skylake).
- **Hardware ray query** (`VK_KHR_acceleration_structure` + `VK_KHR_ray_query`) when the device
  supports it (the test machine's Radeon PRO W6600 does). Same cascade shaders, different
  visibility backend selected at runtime.
- Raster shadow maps remain the direct-shadow source for the existing light passes; ray-traced
  visibility is an optional upgrade for GI rays and contact/sun shadows.

RSM is deliberately **out of scope**: one shadow raster + gather per light scales badly with
Amnesia's many shadow-casting point/spot lamps, is noisy, and leaks at corners. Radiance cascades
scale with probe count rather than light count and support both visibility backends.

## Hard rule: sanity and gameplay lighting stay intact

The Redux fork replaced gameplay light queries with a GPU probe and changed light "reach" to a
separate ray-traced value, which is where its sanity behaviour diverges. We do not do that:

- Do **not** change gameplay light semantics: `iLight` fields (diffuse color, radius, cone, falloff,
  shadow flags), `cLuxMapHelper::GetLightLevelAtPos`, `cLuxPlayerLightLevel`, `cLuxPlayerInDarkness`,
  `cLuxProp_Photocell`, or script light functions.
- Sanity continues to read the original CPU light queries, unchanged.
- The renderer copies light data into its own per-frame GPU buffer. GI/GI brightness, tone mapping or
  probe results never write back into `iLight` objects or gameplay state.
- If a GPU light probe is ever added, it is opt-in, validated against the legacy reading, and keeps
  the legacy result as fallback. Not part of M1–M4.

## Components

1. **Device capabilities (`VulkanDevice`)**
   - Detect and enable `VK_KHR_acceleration_structure`, `VK_KHR_ray_query`,
     `VK_KHR_deferred_host_operations`, buffer device address and `shaderInt64` when available.
   - Expose `GetRayQuerySupported()` and `GetBufferDeviceAddressSupported()`; log the result.
   - Device creation must still succeed without them (software path only).

2. **Compute pipeline (`cVulkanCompute`)**
   - Engine-owned GLSL 450 compute shaders compiled by shaderc (`CompileCompute`).
   - Push descriptors (same `VK_KHR_push_descriptor` path as graphics), push constants, dispatch.
   - Built-in `bool DispatchBuffers(...)` for storage/uniform buffers; image bindings can be added
     when the first cascade pass needs them.

3. **Scene data for lighting**
   - Per-frame light packet buffer (point/spot/box/directional: position, direction, color, radius,
     cone, shadow index, type). Built from the scene lights; gameplay fields are read only.
   - Static per-map triangle BVH built from render meshes (shared by both visibility backends).
   - Hardware: BLAS per static mesh + per-frame TLAS (rigid dynamic instances as TLAS instances).
   - Software: flattened BVH + packed triangle/vertex SSBOs traversed in compute.
   - G-buffer hook in `cRendererDeferred`: normal, linear depth, albedo, roughness/specular,
     camera matrices, existing shadow maps. Frictional's shader files are never modified or
     committed; new passes are our own shaders in the engine source tree.

4. **Radiance cascades**
   - Sparse world-space probe registration (depth subsampling), light culling / light grid,
     ray generation, temporal merge, a-trous filter, screen-space gather.
   - Presets: Low 4 cascades / stride 8 / 8 rays / small base table; Medium 5 / 4 / 8;
     High 6 / 2 / 16 / large base table.
   - Fixed per-frame ray budget, amortized tracing, history reset only on map change or camera cut.
   - Automatic quality downgrade from frame time; hardware RT path gets the higher presets.

## Direct point light shadows (ray traced, range selected)

The original deferred renderer only renders shadow maps for spot lights (and only when the light
has `CastShadows` set). Table candles, torches and similar lamps are `PointLight`s with the default
`core_falloff_linear` LUT, no gobo and no shadow support.

The Vulkan lighting layer takes over a small, bounded set of point lights on the main view:

- **Selection (range / cluster style)**: `cRendererDeferred::AddLightsToLighting` picks point
  lights that are visible, intersect the view frustum, are within 18 m of the camera, have no gobo
  and use the default falloff LUT, excluding the camera-following `PlayerDarknessAmbient` light.
  The nearest 8 candidates are selected. The selected lights are removed from the raster deferred
  light list for the main view and are rendered by a compute pass instead; reflections keep the
  original unshadowed raster path.
- **Direct shadow compute (`LightingDirectPointShadows`, hardware)**: reconstructs world
  position/normal from the G-buffer, evaluates the same diffuse + Blinn-Phong specular terms as
  `deferred_light_frag` using the default falloff LUT, and traces one shadow ray per covered pixel
  per handled light through the static+dynamic TLAS (hardware ray query). Shadowed hits are
  discarded. Specular reads GB3.xy when the game is configured for 4 G-buffer targets and the
  packed normal-alpha / depth-alpha layout when it uses the standard 3 targets
  (`NumOfGBufferTextures=3`, the default).
- **Software fallback** (GPUs without `VK_KHR_ray_query`: Kepler/GCN/Skylake, or when forced):
  `LightingPointShadowMaskSoftware` traces any-hit shadow rays against the static + dynamic BVH
  buffers at reduced resolution (half res at medium/high, quarter res at low) and writes an
  8-bit mask (one bit per handled light). `LightingDirectPointShadowsSoftware` then shades at full
  resolution using the same diffuse/specular math with a 4-tap bilinear-filtered visibility mask.
  Cost is roughly 1/4 (or 1/16 on low) of the per-pixel ray work, with slightly soft shadow edges.
- **Mode override**: `HPL_POINT_SHADOWS=auto|hw|sw|off` (default `auto`: hardware ray query when
  available, otherwise software); `HPL_POINT_SHADOW_SCALE=1..8` overrides the software mask
  divisor. If the dynamic TLAS is unavailable (update failure), the hardware path falls back to the
  software path.
- **Overhead**: bounded by 8 lights per frame, only for pixels inside a handled light's radius, no
  extra shadow maps or geometry passes. Dynamic occluders participate via the existing
  two-instance TLAS (hardware) or dynamic BVH buffers (software).

Sanity/gameplay is unaffected: light objects, their `CastShadows` flags, radii and colors are never
modified; the handling is renderer-only.

Possible follow-ups: tile/cluster lists for >8 lights, temporal accumulation of the software mask,
and flicker/importance weighting in the selection.

## Milestones

- [x] **M1a** device capabilities + log (`VulkanDevice`)
- [x] **M1b** compute shader compiler support + `cVulkanCompute` helper
- [x] **M1c** `VulkanComputeTest` (dispatch + readback + validation, reports ray query support)
- [x] **M1d** per-frame light packet buffer (`cVulkanLighting`), world-light collection and
      G-buffer/camera hook from `cRendererDeferred`; covered by `VulkanLightingTest`
- [x] **M2a** static BVH builder (`cVulkanBvh`), CPU reference trace, software traversal compute
      shader and hardware ray-query path (`cVulkanAccelStructure`) behind `GetRayQuerySupported()`;
      covered by `VulkanRayTraceTest`
- [x] **M2b** collect static scene render meshes from the world into the BVH and upload the nodes,
      triangles and acceleration structure from `cVulkanLighting` (`BuildLightingGeometry` in
      `cRendererDeferred` walks the static container once per world; dynamic objects still to come)
- [x] **M3a** world-space GI passes: irradiance probe grid (SH L1, 12x8x12 probes, 1.5 m spacing,
      8 rays per probe) updated by the software BVH or hardware ray query (both from the same
      triangle/normal buffer), bounced radiance shaded analytically from the point/spot light
      packets, and a screen-space gather of the probe field added into the deferred accumulation
      RGBA8 buffer. Covered by `VulkanGiTest` (software/hardware probe update agreement and
      gather math on synthetic G-buffer images)
- [x] **M3b (part 1)** bounce-point shadow rays (up to the two strongest shadow-casting lights
      per hit), box lights inside their volume, amortized probe updates (slice per frame, full
      refresh when the world/grid origin changes), quality presets via
      `HPL_LIGHTING_QUALITY=low|medium|high` (grid dims, rays per probe, update stride) and
      per-triangle albedo from the average material diffuse texture color (`GetAverageColor` on
      textures; stored in the spare w components of the BVH triangle vertices)
- [x] **M3b (part 2)** dynamic objects in the BVH/TLAS: `cRendererDeferred` collects the visible
      submeshes of the dynamic container every 4th frame and calls `iLighting::SetDynamicGeometry`;
      `cVulkanLighting` keeps a second BVH with reusable mapped node/triangle buffers (software
      path) and `cVulkanAccelStructure::UpdateDynamic` rebuilds the dynamic BLAS and the
      two-instance TLAS (static custom index 0, dynamic custom index 1; hardware path). Both probe
      shader variants trace static + dynamic geometry and shadow rays test both. Covered by
      `VulkanGiTest` (dynamic ceiling brightens the probe, clearing it returns to the static result)
- [x] **M3c (gather/probe optimization)** the probe field is also written into four
      hardware-filtered RGBA16F 3D textures (one per SH L1 coefficient, linear clamp-to-edge
      sampler), so the gather does four `textureLod` trilinear fetches instead of per-pixel
      probe SSBO blending. The gather runs at reduced resolution (1/scale of the screen) into an
      RGBA16F buffer holding indirect rgb + normalized linear depth, then a full-resolution
      depth-aware joint bilateral upsample adds it to the accumulation buffer. This mirrors the
      half-resolution GI + bilateral upsample approach used in modern engines (DDGI/irradiance
      volumes and deferred frame pipelines).
- [ ] **M3b (part 3)** tuning after in-game testing (grid size/spacing, ray count, GI intensity,
      dynamic refresh interval/transform handling) and more accurate per-surface albedo.
      Possible later steps: temporal reprojection/denoise of the low-res GI, probe update culling
      by screen relevance, and light-list clustering for probe rays.
- Quality presets: Low = 10x6x10 grid, 4 rays, update 1/8, gather 1/4; Medium (default) =
      12x8x12, 8 rays, update 1/4, gather 1/2; High = 16x10x16, 16 rays, update 1/2, gather 1/1.
- [ ] **M4** optional ray-traced shadows, quality presets, auto-performance scaling

## Tests

- `VulkanComputeTest` runs offscreen with validation and checks a compute shader writes the
  expected storage-buffer values. It also prints whether hardware ray query is available.
- `VulkanRayTraceTest` builds a test scene BVH, checks a CPU reference trace, then runs the
  software traversal compute shader and (when supported) a hardware ray query compute shader on
  the same rays and compares both against the CPU reference.
- `VulkanPointShadowTest` runs the ray traced point shadow compute pass: the handled point light
  contribution is added when visible, blocked when a dynamic occluder is added to the TLAS, and
  returns when the occluder is removed.
- `VulkanGiTest` runs the probe update on a floor + point light scene through the software BVH
  and hardware ray query (checking bounce, color and occlusion below the floor, and that both
  agree), then runs the gather on synthetic RGBA8 G-buffer images and checks the indirect
  addition and that pixels outside the probe grid are untouched.
- Existing Vulkan tests (`VulkanDeviceTest`, `VulkanSwapChainTest`, `VulkanRenderTest`,
  `VulkanShaderTranslatorTest`) must keep passing with the ray-query feature/extension chain
  enabled.

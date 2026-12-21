# Lighting: ray traced indirect light and point light shadows

Vulkan only. The deferred renderer and the shadow maps of the spot lights are the same as before, and the lighting
layer adds three things on top of them:

- **Indirect light** from a grid of probes around the camera.
- **Shadows for point lights** (candles, torches, lamps), which the original engine does not have.
- **Haze** that glows around flames.

The indirect light also has short rays from what is on the screen, for what the grid is too coarse to know.

Rays use the ray tracing hardware (`VK_KHR_ray_query`) if there is any, and a BVH in a compute shader if not.

## Hard rule: sanity and gameplay lighting stay intact

- Do **not** change gameplay light semantics: `iLight` fields (diffuse color, radius, cone, falloff,
  shadow flags), `cLuxMapHelper::GetLightLevelAtPos`, `cLuxPlayerLightLevel`, `cLuxPlayerInDarkness`,
  `cLuxProp_Photocell`, or script light functions.
- The renderer copies light data into its own buffer. Nothing is ever written back. This is also true for physical light:
  colors and positions are only different in the copy. Sanity and monsters see the lights that Frictional placed.
- `PlayerDarknessAmbient` (follows the player in the dark) gets no shadows and gives no indirect light.
- Frictional's shader files are never changed or committed. All shaders here are in `VulkanLightingShaders.h`.

## Files

| File | What |
| --- | --- |
| `graphics/Lighting.h` | Interface (`iLighting`), settings and the data the renderer sends. `GetLighting()` is NULL on OpenGL. |
| `graphics/RendererDeferred.cpp` | `SetupLighting`, `AddLightsToLighting`, `RenderLighting`: picks lights and objects. |
| `impl/vulkan/VulkanLightingScene` | What the rays hit: static triangles, one mesh per model, and the objects of the frame. |
| `impl/vulkan/VulkanLighting` | Probe grid, shadows and compose. |
| `impl/vulkan/VulkanLightingShaders.h` | All shaders. The ray functions are the same for hardware and software. |
| `impl/vulkan/VulkanBvh` | BVH builder for software rays. |

## A frame

1. **Geometry.** Static triangles are built once per world. A model is built once and shared by all objects that use it.
   Moving an object only changes its matrix. Animated models are refitted when their vertices change. Nothing waits for the GPU.
   Animated objects are left out with software rays.
2. **Probes.** The grid wraps around in its 3D textures, so when the camera moves only the probes that come into range are
   new. A fixed number of probes is updated per frame. Hits are lit by the lights in range. Light bounces once, and
   `kfBounceStrength` makes up for the rest with physical light.
3. **Shadows.** One mask with 4 bits for each of up to 16 lights. Only pixels inside the radius of a light that face the light get rays.
   The mask is then filtered along surfaces, with 8 bits for each light.
4. **Haze.** See below.
5. **Detailed indirect light.** See below.
6. **Compose.** One pass over the screen adds the direct light of all flames and shadow lights, the indirect light and the haze.

The lights with shadows are the nearest 16 flames and point lights that use the default falloff and have no gobo. Shadows fade
out with distance (at 18 m, or before the first light that did not get a place), so nothing pops when the selection changes.

A fourth of the pixels in each 8x8 block trace one ray to each light first. When they agree the whole block gets that result, so
only the edges of shadows need all rays. The rays of a block are in a shared list to keep the entire GPU busy.

All static objects block light, also those without the `CastShadows` flag in the map. More than 4000 walls, floors and other
objects do not have it, and the lantern would shine right through them. The lantern casts shadows from the middle of the swaying
part, the light itself is about 10 cm next to it. When the hands go through a wall the shadows are cast from a point on the
player's side (`cLuxHandObject_LightSource::UpdateShadowSource`).

Candles partly hide behind their own chandelier, so large parts of a room can be in a soft shadow, and there all pixels trace rays.
High quality uses 2 rays and medium 1. A block that needs more than 64 rays only gets 1 for each pixel in high quality too, and
   pixels with more than 4 lights only test half of them. Each pixel aims at another point on the light. The 4x4 blocks use different points too,
so 8x8 pixels have 64 (128 with 2 rays). With the same 16 points everywhere and 4 bits, wide shadow edges had visible steps.

The first filter averages 4x4 pixels, the second 3x3 of those results with 4 pixels between them (weights 1 2 1), which counts all
points the same. It must be the same size everywhere: keeping narrow edges sharper gives them a faint outline, and averaging less
than 8x8 makes them jagged. Both filters cost about 0.5 ms more than the old one (shadows 2.6 to 3.1 ms on average in 25 views).

Objects with an alpha texture are part of the geometry, but triangles that are mostly cut out are not (`GetOpaqueIndices`).
About a fifth of all materials have one, also the chandeliers, where only the chain and the candle flames are cut out.

## Physical light

The original has no indirect light and no shadows for point lights. To make up for that the lights of lamps are placed up to
2 m away from the flame, and the maps have lots of invisible lights with no lamp. Ray traced shadows and indirect light on top
of that still look like the original. So the picture (and only that) is lit in another way:

- The light of a lamp is drawn from its flames, with inverse square falloff (`iLight::SetFlames`, `GetLightingFlame`).
  Chandeliers have 4 lights. All flames together are as bright as the original light halfway out to its radius.
- Lights are added up in linear space.
- Fill lights are drawn at 35%, and box lights at 50%. Fill lights are point lights with little or no specular and without shadows,
  gobo, flicker and flames, and spot lights of about 120 degrees or more without a gobo. The original maps have 1 such spot light,
  the Remastered mod 162.
  What a script adds on top of the color in the map is not toned down, so lightning is as bright as before.
- Other spot lights, lights with a gobo (the lantern) and lights without flames look like before.

`PhysicalLight="false"` under `Graphics` in `main_settings.cfg` turns it off.

## Detailed indirect light

The probes are 1.5 m apart, so they do not know what is in a corner, under a table or behind a shelf (`mbDetailedIndirectLight`).

- In a fourth of the resolution each pixel traces 2 rays of up to 2 m. What they hit is lit just like in the probe pass. Rays that hit
  nothing take the light that comes from their direction out of the probes at their end. So the total stays the same as with the grid
  alone, and there still is one bounce plus `kfBounceStrength`.
- The result is averaged over 16 frames. The place in the last frame comes from the depth and the last camera, and is only used if
  the distance there is the same. Then 8x8 pixels on the same surface are averaged, or 16x16 where there are few frames.
- Compose uses the 4 closest pixels on the same surface. Normal maps have more details than that, and these still come from the grid.

1.02 ms on average in 7 views of real maps with 1920x1080, 1.27 ms at most. `DetailedIndirectLight="false"` under `Graphics` in
`main_settings.cfg` turns it off. In the test the floor under a large box goes from 52 to 14, the grid alone leaves it at 52.

## Haze

The air around flames sends some of their light to the camera (`mfFogStrength`). It is only there with physical light, and only for flames:
the lantern is right at the camera and would put a veil over the entire picture. The fog areas of the maps are not changed.

- Made in a fourth of the resolution. How much light there is along a view ray has an exact solution for each flame.
- For shadows each pixel tests one point on the view ray for each flame, closer together near the flame. 8x8 pixels test 64 different
  points and the filter averages them. When there are many flames, weak ones only get a ray in some of the pixels.
- Both the filter and the compose pass use the distance, so the haze stops at edges. There is no noise that changes with time.
- The haze only adds light. It does not darken what is far away.

0.19 ms on average in 25 views of real maps and 0.50 ms at most, in the rainy hall. `LampHaze` under `Graphics` in `main_settings.cfg`
is the strength: 1 is normal, 0 turns it off, 4 is the most. Dark places near flames get a bit brighter in the picture. Gameplay light levels do not use it.

## Shadow maps and frame times

Spot lights still use the shadow maps of the engine. A light keeps its map until something in it moves, but there was only 1 map
for high resolution, so with more than one such light in view all were rendered every frame. The original maps have 83 of these
lights and the Remastered mod 373. Now there are 24 high, 16 medium and 16 low resolution maps (about 60 MB).

After each map the log has the average frame time, what the CPU waited for, the GPU time before, in and after the lighting, and how
many shadow maps were rendered. Loading and time out of focus do not count, unlike in `Medium framerate` at the end.

## Settings

Options menu, Graphics, Advanced. Applied without a restart.

| Menu | Config (`[Graphics]`) | Effect |
| --- | --- | --- |
| Lighting | `LightingQuality` 0-3 | Off / Low / Medium / High. Size of the grid, rays per probe and probes per frame. Off is the original look. |
| Shadows | `ShadowsActive` | Also turns ray traced shadows on and off. |
| Shadow quality | `ShadowQuality` 0-2 | Hard / soft / soft with up to 2 rays. Spot light shadow maps as before (those need a restart). |
| Shadow resolution | `ShadowResolution` 0-2 | Mask in 1/4, 1/2 or full resolution. Spot light shadow maps as before (those need a restart). |

The language files of the game have no text for "Lighting", so the English text in `LuxMainMenu_Options.cpp` is used. Add
`Lighting` and `LightingTip` to the `OptionsMenu` category of a language file to translate it. The option is hidden on OpenGL.

The lighting needs the 32 bit G-buffer, so the `GBufferType` config variable is gone.

## Performance

`VulkanLightingBenchmark <lighting 0-3> <shadow quality 0-2> <shadow resolution 0-2> [software rays 0-1]` renders a hall with
moving objects in 1920x1080. The last argument is for physical light (16 shadow lights, 20 more without). Radeon PRO W6600, GPU time:

| Settings | Shadows | Compose |
| --- | --- | --- |
| Physical, high shadows, lamps with 5 m radius (`2 2 2 0 5 0 1`) | 1.53 ms | 0.48 ms |
| Physical, high shadows, lamps with 7 m radius (`2 2 2 0 7 0 1`) | 2.39 ms | 0.61 ms |
| Physical, high shadows, 12 m (`2 2 2 0 12 0 1`) | 4.25 ms | 0.99 ms |
| Physical, medium shadows, 7 m (`2 1 2 0 7 0 1`) | 2.21 ms | 0.60 ms |
| Not physical, high shadows, 20 m (`2 2 2 0 20 0 0`) | 2.85 ms | 0.47 ms |

The geometry and lights of four real maps (24 views, the 8th argument loads a scene from a file): shadows take 2.9 ms on average and
9.2 ms at most, in the middle of the rainy hall with its many chandeliers. The test hall has much less soft shadow than that.
In 25 views of maps with more and larger lights, the ray limit took the shadows from 3.4 to 2.6 ms on average, and from 10 to 7 ms at most.

Older numbers without physical light and with 8 shadow lights, CPU + GPU time per frame:

| Settings | Average | Worst |
| --- | --- | --- |
| Before the rewrite, medium | 6.51 ms | 16.74 ms |
| Before the rewrite, high | 6.79 ms | 18.96 ms |
| Low, low, low (`1 0 0`) | 0.71 ms | 1.00 ms |
| Medium, medium, medium (`2 1 1`) | 0.91 ms | 1.23 ms |
| Medium, medium, high (`2 1 2`, default) | 1.58 ms | 2.08 ms |
| High, high, high (`3 2 2`) | 3.32 ms | 3.98 ms |
| Medium, medium, medium with software rays | 2.51 ms | 3.15 ms |

The time of the shadows depends on how much of the screen the lights reach. In a real map (`00_rainy_hall`) they took 5.6 ms
with high quality and resolution. With lights that reach 20 m the benchmark
(`2 2 2 0 20`) takes 5.04 ms, and 5.65 ms if all lights are chandeliers (`2 2 2 0 20 0.5`).

Shadows are cast from the flames of a lamp and not from its light, see `cLuxProp_Lamp::SetupShadowSource`. The lights are often
more than a meter away from the flame. Without physical light, lamps with three flames or more cast shadows from a ring.

The GPU time of each pass is in `hpl.log` when a map is changed or the game ends.

## Ambient occlusion

On Vulkan the SSAO is made by `impl/vulkan/VulkanAmbientOcclusion` (`GetAmbientOcclusion()`, NULL on OpenGL, which still
uses the shaders of the game). The options in the menu are the same: on/off, samples and resolution.

It has the same curve and radius as the original, so the game is as dark as before. Ground truth occlusion (GTAO) was tried
first, but the original also darkens open floors and ceilings at an angle, and without that they get about twice as bright.

What is new: all pixels in a 4x4 block have different samples and are put together by a filter that knows depth and normal.
This removes the grid pattern and the blur over edges. More samples now also make a difference; the original shader always
reads the same part of its sample texture.

`VulkanAmbientOcclusionTest [game folder] [image folder]` compares look and time with the original shaders. 1920x1080,
Radeon PRO W6600:

| Samples | Original, half | New, half | New, full |
| --- | --- | --- | --- |
| 4 | 0.13 ms | 0.13 ms | 0.35 ms |
| 8 (default) | 0.15 ms | 0.15 ms | 0.42 ms |
| 16 | 0.18 ms | 0.17 ms | 0.56 ms |
| 32 | - | 0.21 ms | 0.85 ms |

## Tone mapping

On Vulkan the scene is drawn to a float buffer, so lights that add up to more than white are not cut off. At the end of the
scene `impl/vulkan/VulkanToneMapping` (`GetToneMapping()`, NULL on OpenGL) brings them back with the curve from Uncharted 2 by
John Hable. HUD and menus come after that and are not changed. The bloom also comes after it, and would make bright light white again if
it was added like in the original. With tone mapping it adds less the brighter the picture already is.

The colors of the game are made for the screen, so they are made linear before the curve. The exposure is set so that dark
colors do not change: 0.1 -> 0.10, 0.2 -> 0.20, 0.3 -> 0.29, 0.5 -> 0.45, 0.7 -> 0.57, 1 -> 0.68, 2 -> 0.80, 6 -> 0.85.
`ToneMappingWhite` (0.5-1, default 0.85) under `Graphics` in `main_settings.cfg` sets how bright the brightest light gets.

It takes 0.02 ms at 1920x1080. `ToneMapping="false"` under `Graphics` in `main_settings.cfg` turns it off, then bright light is
cut off at white like in the original. There is no menu option. Gameplay light levels do not use the picture, so sanity is not changed.

## Anti-aliasing

On Vulkan the edge smooth option uses CMAA2 by Intel (`impl/vulkan/VulkanAntiAliasing`, `GetAntiAliasing()`, NULL on OpenGL)
instead of the original effect, which still is used on OpenGL. It runs on the whole scene right after the tone mapping, so also on
translucent things, but not on the HUD and menus. Only the picture is needed: it finds the edges, looks for steps in long lines
and mixes the pixels along the line. Flat areas and faint details are not touched, so the picture stays sharp.

Colors are mixed as light (squared), and the edge threshold is that of the highest preset (0.05) since the game is dark.

Measured at 1920x1080 on a Radeon PRO W6600: 0.05-0.09 ms for views without textures, 0.29 ms for a picture with strong details
everywhere. `hpl.log` has the time in the game. 83-85% of the jaggedness is gone for lines that are nearly horizontal or vertical, 70%
at 25 degrees and 40% at 45 degrees.

It only knows the current frame, so thin things would still shimmer when the camera moves. The temporal part after it mixes such
pixels with the last frame:

- Only where there is contrast, and only a little (20%) at the lines CMAA2 has smoothed, since those already are steady.
- The place in the last frame comes from the depth and the two cameras. The camera is not jittered and there are no motion vectors.
- The last frame is not used if it was off screen, or if the distance there was another one (it has moved, or was behind something).
  Its color is also limited to the colors that are around the pixel now, so things that move by themselves leave no trail. They
  are not kept steady either.
- When the picture moves fast less of the last frame is used, as it only would blur.

In the test 64-70% of the flicker of bars thinner than a pixel is left when walking or turning slowly, 91% when turning fast, and fine
patterns stay as sharp as without it except when turning fast (87%). It takes 0.27 ms at 1920x1080, at most 0.45 ms with details in every
pixel. `TemporalAntiAliasing="false"` under `Graphics` in `main_settings.cfg` turns only this part off.

## Tests

- `VulkanRayTraceTest`: random rays against static triangles and moved, scaled and mirrored objects, compared with all
  triangles tested on the CPU.
- `VulkanLightingTest [image folder]`: renders a room and checks brightness, shadows (moved and animated objects, strength,
  edges), color bleeding, stability, light leaks, the quality levels, and that hardware and software look the same. Also
  haze (brightness, shadows in the air, none through walls), detailed indirect light, physical light, a chandelier in a room (look at the pictures), and the color and alpha of compressed textures.
- `VulkanToneMappingTest`: dark colors stay the same, bright ones are not cut off, and blending to the float buffer.
- `VulkanAntiAliasingTest [picture] [result]`: edges in all directions get closer to the perfect edge, straight edges and faint
  details do not change, and too many edges are harmless. With a moving camera
  thin bars flicker less, patterns stay sharp and a moving box leaves no trail. With a raw 1920x1080 RGBA picture it smooths and times that one.

The first two run in hardware and software, all with validation on. `VulkanLightingTest <folder> <part>` runs only a part of it, so
that all parts can run at the same time (`common`, `basic_hw`, `basic_sw`, `physical_hw`, `physical_sw`, `compare`). Never run
the benchmark at the same time as something else, the times would be wrong.

## Not done

- More than 16 shadow lights at a time.
- Translucent materials neither block nor bounce light. Alpha tested triangles are either solid or not there.
- Objects have one color each in the indirect light (the average of the texture).

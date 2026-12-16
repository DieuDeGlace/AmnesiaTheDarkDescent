# Vulkan startup crash: handoff (2026-12-15)

Task: find and fix a crash when the game starts with `Renderer="Vulkan"`.
Read `VULKAN_HANDOFF.md` first for the rules, paths, build and code style.

## What happened

The user started the game with Vulkan (build of commit `be13ab6`) at 20:23. It crashed within seconds.

- `Documents\Amnesia\Main\hpl.log` ends with these lines, with no error or warning:
  - `Vulkan device: AMD Radeon PRO W6600`, API 1.4.315
  - `Vulkan swap chain: 1920x1080, 3 images, vsync`
- Windows event: `c0000005`, faulting module `unknown`, fault offset `0`, BEX64 with P9 = `8` (execute).
  **This is a call through a NULL function pointer**, not a bad data read.
- No minidump was kept (only `Report.wer`), and the build has no PDB.
- `vulkan_shader_cache` in the game folder has 3 files, all written at 20:23:54. The crash event is at 20:23:55.
- The installed exe and DLLs have the same hashes as the build output.
- The run before it, with OpenGL, wrote `main_settings.cfg`. The game does that when it exits normally.

## Where it is

After the swap chain, so after that log line in `cLowLevelGraphicsVulkan::Init`. Three shaders were compiled,
so it most likely got through `Init` and into `cGraphics::Init` (`graphics/Graphics.cpp`):

1. mesh, texture and decal creators
2. `CheckFeatureSupport`, which compiles `_test_array_support_frag.glsl` (probably the first cached shader)
3. the renderer constructors and `LoadData`
4. `Adding engine materials` is logged. **This line is not in the log, so the crash is before it.**

The log may be missing its last lines if it is not flushed on a crash. Check `Log` before relying on this.

## Checked

- A search for `gl*(` calls outside the OpenGL backend files found none in the engine that run. It skipped the
  OpenGL backend files (`SDLTexture`, `GLSLProgram` and so on), so a helper in those that Vulkan code still
  reaches is **not** ruled out. GLEW pointers are NULL without an OpenGL context, which would look like this.
- `VulkanRenderTest` passes with 0 validation errors on the same GPU, but it uses `InitOffscreen`. It does not
  cover the window path, `cGraphics::Init` or the renderers' `LoadData`.

The cause is **not known**.

## Suggested steps

1. Get a stack. Build with symbols (`/Zi` for compile, `/DEBUG /OPT:REF /OPT:ICF` for link) and add an unhandled
   exception filter or WER LocalDumps that keeps a dump. With a NULL call, the return address at the top of the
   stack (`[rsp]`) is the caller.
2. Try to reproduce it without the game: a test that uses `InitOffscreen`, then makes the renderers and calls `LoadData`.
   It can read the shaders from the Steam folder, but never copy or commit them.
3. Function pointers worth checking for NULL: `mpCmdPushDescriptorSet` in `VulkanDevice.cpp`, and GLEW functions.
4. If it can not be reproduced, add `Log` lines between the steps above and ask the user for a new log.
5. Fix it, add a regression test, run all four Vulkan tests, then commit and push.

## Rules

- Do not start the game. The user does that, ask them for the new `hpl.log`.
- Do not change files in the Steam folder without asking. Tell the user which files to copy.
- `HPL_VULKAN_VALIDATION=1` (environment variable) puts validation messages in `hpl.log`.
- The user can go back with `Renderer="OpenGL"` in `Documents\Amnesia\Main\main_settings.cfg`.
- The scratchpad was cleared, so `vkbuild.ps1` and `license_header.txt` are gone. Build with cmake directly:
  `C:\Tools\cmake-3.28.1-windows-x86_64\bin\cmake.exe --build C:\Users\DieuDeGlace\Documents\Amnesia-Vulkan-Tests\build_win64 --config Release --target Amnesia`

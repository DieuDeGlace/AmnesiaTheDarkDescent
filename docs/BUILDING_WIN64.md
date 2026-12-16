# Building Amnesia: The Dark Descent for Windows 64-bit

This guide covers setting up the x64 dependencies for the 64-bit Windows port.

## Prerequisites

- Visual Studio 2019 or 2022 with C++ workload
- CMake 3.16+ (download from https://cmake.org/download/)
- Git
- vcpkg (optional but recommended for dependencies)

## First Step: Extract dependencies.zip

The headers and prebuilt libraries are shipped in `HPL2/dependencies.zip`, as in the
original repository. Extract it into `HPL2/` before configuring, so that you get
`HPL2/include`, `HPL2/lib`, `HPL2/sources` and `HPL2/OALWrapper`:

```powershell
# From repository root
Expand-Archive HPL2\dependencies.zip -DestinationPath HPL2
```

These folders are ignored by git. If you change a file in them (for example a header
or a library in `HPL2/lib/win64`), put the changed file back into `dependencies.zip`.

The zip already contains the x64 versions of Newton Dynamics 3.14 and AngelScript,
and the x64 import libraries in `HPL2/lib/win64`. The runtime DLLs (SDL2, OpenAL, GLEW,
DevIL, ogg/vorbis/theora, zlib) come from vcpkg, see below.

## Dependencies Overview

The original game shipped with 32-bit Windows libraries. For 64-bit, we need to obtain or build x64 versions of each dependency.

| Library | Version | Source | Notes |
|---------|---------|--------|-------|
| SDL2 | 2.28+ | [libsdl.org](https://libsdl.org) | Download VC dev libs |
| OpenAL Soft | 1.23+ | [openal-soft](https://github.com/kcat/openal-soft) | Download release or build |
| GLEW | 2.2+ | [glew.sourceforge.net](https://glew.sourceforge.net) | Download binaries |
| DevIL | 1.8+ | [openil.sourceforge.net](https://openil.sourceforge.net) | Need to build from source |
| libogg | 1.3+ | [xiph.org](https://xiph.org/downloads/) | vcpkg or build |
| libvorbis | 1.3+ | [xiph.org](https://xiph.org/downloads/) | vcpkg or build |
| libtheora | 1.1+ | [xiph.org](https://xiph.org/downloads/) | vcpkg or build |
| Newton Dynamics | 3.14 | [github.com/MBER/newton-dynamics](https://github.com/newton-dynamics/newton-dynamics) | Build from source |
| AngelScript | 2.35+ | [angelcode.com](https://www.angelcode.com/angelscript/) | Build from source |
| zlib | 1.3+ | [zlib.net](https://zlib.net) | Download or vcpkg |
| FBX SDK | ~~2012~~ | ~~Autodesk~~ | **Unavailable** - use SKIP_FBX_LOADER |

## Quick Setup with vcpkg

The easiest way to get most dependencies is vcpkg:

```powershell
# Install vcpkg if you don't have it
git clone https://github.com/microsoft/vcpkg.git
cd vcpkg
.\bootstrap-vcpkg.bat

# Install dependencies (x64)
.\vcpkg install sdl2:x64-windows
.\vcpkg install openal-soft:x64-windows
.\vcpkg install glew:x64-windows
.\vcpkg install libogg:x64-windows
.\vcpkg install libvorbis:x64-windows
.\vcpkg install libtheora:x64-windows
.\vcpkg install zlib:x64-windows
.\vcpkg install devil:x64-windows
```

Then configure with CMake toolchain:
```powershell
cmake -B build -S . -G "Visual Studio 17 2022" -A x64 ^
    -DCMAKE_TOOLCHAIN_FILE=path/to/vcpkg/scripts/buildsystems/vcpkg.cmake
```

## Manual Setup

Create the directory `HPL2/lib/win64/` and place the following files:

### From SDL2 VC Development Libraries
- `SDL2.lib`
- Copy `SDL2.dll` to output directory

### From OpenAL Soft
- `OpenAL32.lib` (yes, still named 32 even for x64)
- Copy `OpenAL32.dll` to output directory

### From GLEW
- `glew32.lib`
- Copy `glew32.dll` to output directory

### Libraries to Build

#### Newton Dynamics
1. Clone: `git clone https://github.com/newton-dynamics/newton-dynamics.git`
2. Checkout version 3.14 (the original game used Newton 2, this port targets 3.14)
3. Build with CMake targeting x64
4. Copy `newton.lib` to `HPL2/lib/win64/`

#### AngelScript
1. Download from [angelcode.com](https://www.angelcode.com/angelscript/)
2. Open `angelscript/projects/msvc2019/angelscript.sln`
3. Build Release x64
4. Copy `angelscript64.lib` to `HPL2/lib/win64/` as `angelscript.lib`

## FBX SDK Workaround

The FBX SDK 2012 is no longer available from Autodesk. Options:

1. **Skip FBX loader** (recommended): Build with `HPL2_SKIP_FBX=ON`. The game only needs FBX for importing new meshes in the editor. The game itself uses pre-converted `.msh` files.

2. **Use Assimp**: Replace the FBX loader with Assimp, which can read FBX files.

3. **Archive copy**: If you have a legal copy of FBX SDK 2012, you can use it, but the calling conventions and structures may need adjustment for x64.

## Building

```powershell
# From repository root
mkdir build
cd build
cmake .. -G "Visual Studio 17 2022" -A x64 -DHPL2_SKIP_FBX=ON
cmake --build . --config Release
```

## Code Changes for x64

The following code changes are required for the 64-bit build:

### 1. Pointer casts
Replace `(int)pointer` with `(intptr_t)pointer` throughout the codebase.

### 2. AngelScript bindings
The x64 calling conventions for script function callbacks need updating. See `HPL2/core/sources/impl/SqScript.cpp`.

AngelScript 2.37 requires an explicit parameter direction: a bare `string&` in a registered
declaration (for example `AddFunc("void PreloadSound(string& asFile)", ...)`) is an in/out
reference, so map scripts passing string literals fail to compile with `Not a valid reference`.
Use `string &in` for read-only string parameters.

### 3. Serialization
Check `sizeof(long)` assumptions in save file serialization. On Windows, `long` is 32-bit in both x86 and x64, so this may not be an issue.

### 4. Newton callbacks
Newton physics callback functions need to match the x64 calling convention.

## Testing

After building, test with:
1. Launch the game to main menu
2. Start a new game
3. Verify physics objects work correctly
4. Save and load a game
5. Play through the first map completely

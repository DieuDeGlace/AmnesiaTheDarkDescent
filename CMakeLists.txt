# Amnesia: The Dark Descent - 64-bit + Vulkan port
#
# Top level build for all platforms. The original game used Visual Studio 2010
# project files on Windows and the HPL2/core + amnesia/src CMake files on Linux/macOS.
#
# Usage (Windows):
#   mkdir build && cd build
#   cmake .. -G "Visual Studio 17 2022" -A x64
#   cmake --build . --config Release
#
cmake_minimum_required(VERSION 3.16)
project(AmnesiaVulkan VERSION 1.4.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# USE_SDL2 (HPL2/core) and USE_GAMEPAD (amnesia/src/game) are set by the sub projects.
option(HPL2_SKIP_FBX "Skip FBX loader (use pre-converted .msh meshes only)" ON)
option(HPL2_LTO "Link time optimization for Release builds" ON)

##################################
# Link time optimization
# The sub projects ask for CMake 2.8, which leaves policy CMP0069 unset and makes CMake
# ignore IPO for them. Default it to NEW so the setting reaches every target.
if(HPL2_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT HPL2_IPO_SUPPORTED OUTPUT HPL2_IPO_ERROR LANGUAGES C CXX)
    if(HPL2_IPO_SUPPORTED)
        set(CMAKE_POLICY_DEFAULT_CMP0069 NEW)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
    else()
        message(STATUS "Link time optimization not supported: ${HPL2_IPO_ERROR}")
    endif()
endif()

##################################
# Prebuilt dependencies check (same folders HPL2/core/CMakeLists.txt uses)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(HPL2_PLATFORM_BITS 64)
else()
    set(HPL2_PLATFORM_BITS 32)
endif()

if(WIN32)
    set(HPL2_DEP_LIB "${CMAKE_CURRENT_SOURCE_DIR}/HPL2/lib/win${HPL2_PLATFORM_BITS}")
elseif(APPLE AND HPL2_PLATFORM_BITS EQUAL 64)
    set(HPL2_DEP_LIB "${CMAKE_CURRENT_SOURCE_DIR}/HPL2/lib/macosx64")
elseif(APPLE)
    set(HPL2_DEP_LIB "${CMAKE_CURRENT_SOURCE_DIR}/HPL2/lib/macosx")
elseif(HPL2_PLATFORM_BITS EQUAL 64)
    set(HPL2_DEP_LIB "${CMAKE_CURRENT_SOURCE_DIR}/HPL2/lib/linux/lib64")
else()
    set(HPL2_DEP_LIB "${CMAKE_CURRENT_SOURCE_DIR}/HPL2/lib/linux/lib")
endif()

message(STATUS "Building ${HPL2_PLATFORM_BITS}-bit, dependencies: ${HPL2_DEP_LIB}")
if(NOT EXISTS "${HPL2_DEP_LIB}")
    message(WARNING "Dependencies library folder not found: ${HPL2_DEP_LIB}\n"
                    "See docs/BUILDING_WIN64.md for how to get the 64-bit dependencies.")
endif()

##################################
# Global definitions
if(WIN32)
    # The engine checks WIN32 (MSVC itself only defines _WIN32)
    add_compile_definitions(
        WIN32
        _WINDOWS
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
        _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
    )
elseif(APPLE)
    add_compile_definitions(MAC_OS)
elseif(UNIX)
    add_compile_definitions(LINUX)
endif()

##################################
# Engine and game
add_subdirectory(HPL2/core)
add_subdirectory(amnesia/src/game)
# add_subdirectory(amnesia/src/launcher)

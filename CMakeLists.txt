# UEFA Champions League 2006-2007 (Xbox 360, Europe, Title ID 45410811) for PC on ReXGlue: public (offline) build.
# SDK boilerplate in generated/rexglue.cmake (made by the SDK's codegen). The ReGPU renderer plugin
# (rexgpu-regpu.dll, Vulkan) is built from .\regpu by tools\windows\build_regpu.ps1. See BUILDING.md.

cmake_minimum_required(VERSION 3.25)
project(uefa0607 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(generated/rexglue.cmake)

# vpkd3d128 FLOAT16 sign fix: codegen output is patched after every codegen run (tools/windows/fix_vpkd3d.ps1).
if(WIN32)
    add_custom_command(TARGET uefa0607_codegen POST_BUILD
        COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/windows/fix_vpkd3d.ps1"
        VERBATIM)
endif()

set(UEFA0607_SOURCES
    src/main.cpp
    src/uefa0607_hooks.cpp
    src/offline/offline_setup.cpp
)

if(WIN32)
    add_executable(uefa0607 WIN32 ${UEFA0607_SOURCES})
else()
    add_executable(uefa0607 ${UEFA0607_SOURCES})
endif()

rexglue_setup_target(uefa0607 GPU_PLUGINS xenos)

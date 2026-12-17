# rexgpu-regpu.dll for UEFA CL 06-07: ReGPU from braaap-stututu/ReGPU main (third_party\ReGPU, Vulkan only; owner,
# 8 Dec 2026: every new port renders with Vulkan) as a ReXGlue GPU plugin, loaded with
# --gpu_plugin=regpu --gpu_backend=vulkan (Glue2GPU's approach, MIT; the fork's plugins/glue2gpu and Euro 2008's glue).
# Built by tools\windows\build_regpu.ps1 against this project's .\sdk (same compiler: clang, -mcx16).
cmake_minimum_required(VERSION 3.25)
project(rexgpu_regpu CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# std::atomic and the guest's sync / lwsync inline instead of library calls (the fork's README; FM3 +10.5 %).
add_compile_options(-mcx16)
# A .pdb beside rexgpu-regpu.dll, so crash stacks (rexgpu-regpu.dll+offset) can be resolved to functions.
add_compile_options(-g -gcodeview)
add_link_options("LINKER:/DEBUG")

# The ReXGlue SDK source the game's .\sdk was built from (headers, SIMDe): third_party\rexglue-sdk (BUILDING.md);
# else the installed .\sdk.
set(UCL_REXGLUE_SRC "" CACHE PATH "ReXGlue SDK source the game's .\\sdk was built from (empty: search)")
set(_ucl_rexglue "${UCL_REXGLUE_SRC}")
if(NOT EXISTS "${_ucl_rexglue}/include/rex/ppc/context.h")
    foreach(_c "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/rexglue-sdk" "${CMAKE_CURRENT_SOURCE_DIR}/../sdk")
        if(EXISTS "${_c}/include/rex/ppc/context.h")
            set(_ucl_rexglue "${_c}")
            break()
        endif()
    endforeach()
endif()
message(STATUS "ReXGlue headers for ReGPU: ${_ucl_rexglue}")
set(UCL_REGPU "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/ReGPU" CACHE PATH "braaap-stututu/ReGPU main checkout")
set(REGPU_FFX "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/FidelityFX/Kits/FidelityFX" CACHE PATH
    "FidelityFX SDK Kits/FidelityFX (FSR1 headers)")
# DXC with SPIR-V output for ReGPU's own compute shaders (Microsoft's release in third_party\dxc has it).
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dxc/bin/x64/dxc.exe")
    set(REGPU_DXC_EXE "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dxc/bin/x64/dxc.exe" CACHE FILEPATH "" FORCE)
endif()

find_package(rexglue CONFIG REQUIRED)

# ReGPU without its Vd* exports, against ReXGlue's PPCContext (regpu::driver).
set(REGPU_GUEST_ABI rexglue CACHE STRING "" FORCE)
set(REGPU_REXGLUE_DIR "${_ucl_rexglue}" CACHE PATH "" FORCE)
# NVIDIA DLSS on Vulkan (ReGPU src/gpu/dlss.cpp): the DLSS SDK in third_party\dlss (BUILDING.md, optional),
# nvngx_dlss.dll ships beside the exe. Without the folder ReGPU builds its stubs and DLSS reports unavailable.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dlss/include/nvsdk_ngx_vk.h")
    set(REGPU_DLSS ON CACHE BOOL "" FORCE)
    set(REGPU_DLSS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dlss" CACHE PATH "" FORCE)
endif()
add_subdirectory("${UCL_REGPU}" regpu)

# The shipped pipeline list (Host::pipelineSeed), merged from players' pipelines.manifest files later. Empty: none.
set(UCL_PIPELINE_SEED "${CMAKE_CURRENT_SOURCE_DIR}/seed/pipelines.manifest" CACHE FILEPATH "Pipeline seed manifest")
set(_seed_cpp "${CMAKE_CURRENT_BINARY_DIR}/ucl_pipeline_seed.cpp")
set(_seed_hex "")
if(EXISTS "${UCL_PIPELINE_SEED}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${UCL_PIPELINE_SEED}")
    file(READ "${UCL_PIPELINE_SEED}" _seed_hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _seed_hex "${_seed_hex}")
endif()
file(WRITE "${_seed_cpp}.tmp" "extern const char kUclPipelineSeed[] = {${_seed_hex}0};\n")
file(COPY_FILE "${_seed_cpp}.tmp" "${_seed_cpp}" ONLY_IF_DIFFERENT)

add_library(rexgpu-regpu SHARED
    src/plugin_main.cpp src/regpu_graphics_system.cpp src/overlay_vk.cpp src/stack_dump.cpp "${_seed_cpp}"
    src/uefa0607_static_shaders.cpp src/uefa0607_iso.cpp src/uefa0607_boot_screen.cpp src/uefa0607_vp6.cpp) # [uclboot]
target_link_libraries(rexgpu-regpu PRIVATE regpu rex::runtime dbghelp shell32 gdi32)
# overlay_vk.cpp (the F1 panel over ReGPU's swap chain, [nobk-overlay]) needs the Vulkan types only.
target_include_directories(rexgpu-regpu PRIVATE "${UCL_REGPU}/src" "${UCL_REGPU}/thirdparty/Vulkan-Headers/include")

// rexgpu-regpu.dll: loaded by ReXGlue's LoadGpuPlugin("regpu") (--gpu_plugin=regpu).
#include <string_view>

#include <rex/system/gpu_plugin.h>

#include "regpu_graphics_system.h"

extern "C" REX_GPU_PLUGIN_EXPORT uint32_t rex_gpu_abi_version(void)
{
    return rex::system::kGpuPluginAbiVersion;
}

extern "C" REX_GPU_PLUGIN_EXPORT rex::system::IGraphicsSystem* rex_gpu_create(
    uint32_t abi_version, const rex::system::GpuCreateInfo* info)
{
    if (abi_version != rex::system::kGpuPluginAbiVersion || !info ||
        info->struct_size < sizeof(rex::system::GpuCreateInfo))
        return nullptr;
    // [vulkan] braaap-stututu/ReGPU renders with Vulkan only (since 20 Nov 2026): accept "vulkan" and "any"
    // (the fork's Glue2GPU still asked for "d3d12", its last D3D12 day).
    std::string_view backend = info->backend ? info->backend : "any";
    if (backend != "any" && backend != "vulkan")
        return nullptr;
    return new glue2gpu::ReGpuGraphicsSystem();
}

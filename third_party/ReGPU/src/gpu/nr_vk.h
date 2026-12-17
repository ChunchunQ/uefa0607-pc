#pragma once
#include <cstdint>

#include "gpu/vk/device.h"
#include "gpu/vk/resources.h"

// [nobk-nrvk] DLSS 5 neural rendering ("DLSSNR", NGX feature 18) on Vulkan, after DLSS / DLAA (nr_vk.cpp).
// The model the game asks for: 0 off, 1 full, 2 fast (REGPU_NR_PRESET in the process environment, set by the glue
// from its settings and read every frame).
int NrVkPreset();

struct NrVkFrame
{
    // Colour (the upscaler's output) and depth / motion sampled (SHADER_READ_ONLY_OPTIMAL), the output a storage image
    // (GENERAL), the same size and format as the colour.
    const vk::Image *color, *output, *depth, *motion;
    uint32_t width, height;             // colour / output
    uint32_t renderWidth, renderHeight; // depth / motion: their top-left part
    float motionScaleX, motionScaleY;   // motion texture values -> render pixels
    bool depthInverted, reset;
};

// False until DLSS is up (DlssInit), without nvngx_dlssnr.dll beside the executable, or when the runtime refuses.
bool NrVkInit(vk::Device& device);
// Records the pass into `cb` (the real command buffer, outside rendering).
bool NrVkEvaluate(VkCommandBuffer cb, const NrVkFrame& frame);

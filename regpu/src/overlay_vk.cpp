// [nobk-overlay] ReXGlue's ImGui overlays drawn into ReGPU's Vulkan present (see overlay_vk.h). A port of overlay.cpp
// (D3D12): the capture side (ImmediateDrawer -> Recording) is the same; the replay is Vulkan, recorded into the command
// buffer ReGPU is recording for the present (Host::presentOverlayVk) with dynamic rendering. It uses the SPIR-V of Dear
// ImGui's Vulkan backend (overlay_vk_shaders.inc, v1.92.5, MIT) but not the backend itself: the app's ImGui output arrives
// as ImmediateDrawer batches (the layout of ImDrawVert), not as ImDrawData in a context this DLL could render.
#include "overlay_vk.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES // (ReGPU loads Vulkan at run time; every call below goes through the device's table)
#endif
#include <vulkan/vulkan.h>

#include <rex/logging.h>

#include "overlay_vk_shaders.inc"

namespace glue2gpu
{
namespace
{
constexpr uint32_t kFrames = 3;           // upload buffers: draws in flight (a slot is reused after its commands ran)
constexpr uint32_t kMaxTextures = 512;    // descriptor sets: one per live overlay texture
constexpr uint64_t kMinUpload = 1u << 20; // first size of a slot's upload buffer

// ---- The capture side: identical to overlay.cpp (no GPU here) --------------------------------

// Pixels on the CPU; the GPU copy is made at the first replay (the present's thread).
struct TextureData
{
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
    bool linear = true;
    // Present's thread only:
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    ~TextureData();
};

class OverlayTexture final : public rex::ui::ImmediateTexture
{
public:
    OverlayTexture(std::shared_ptr<TextureData> data) : ImmediateTexture(data->width, data->height), data_(std::move(data)) {}
    const std::shared_ptr<TextureData>& data() const { return data_; }

private:
    std::shared_ptr<TextureData> data_;
};

struct CapturedDraw
{
    uint32_t count, index_offset;
    int32_t base_vertex;
    std::shared_ptr<TextureData> texture; // null: white
    uint32_t left, top, width, height;    // scissor, render target pixels
};
struct CapturedBatch
{
    std::vector<rex::ui::ImmediateVertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<CapturedDraw> draws;
};
struct Recording
{
    uint32_t rt_w = 0, rt_h = 0;
    float coord_w = 0, coord_h = 0;
    std::vector<CapturedBatch> batches;
};

// ImmediateVertex is Xenia's {float x, y, u, v; uint32_t color (RGBA8)}: the layout the shaders' inputs below expect.
static_assert(sizeof(rex::ui::ImmediateVertex) == 20, "ImmediateVertex must be 20 bytes (pos, uv, RGBA8)");

// ---- Replay-side state (one overlay per process) -----------------------------------------------

#define NOBK_VK_FUNCTIONS(X)                                                                                         \
    X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory)  \
    X(CreateImageView) X(DestroyImageView) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements)           \
    X(BindBufferMemory) X(MapMemory) X(UnmapMemory) X(CreateSampler) X(CreateDescriptorSetLayout)                    \
    X(CreatePipelineLayout) X(CreateDescriptorPool) X(AllocateDescriptorSets) X(FreeDescriptorSets)                  \
    X(UpdateDescriptorSets) X(CreateShaderModule) X(DestroyShaderModule) X(CreateGraphicsPipelines) X(DestroyPipeline) \
    X(CmdPipelineBarrier2) X(CmdCopyBufferToImage) X(CmdBeginRendering) X(CmdEndRendering) X(CmdBindPipeline)       \
    X(CmdBindDescriptorSets) X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) X(CmdSetViewport) X(CmdSetScissor)        \
    X(CmdPushConstants) X(CmdDrawIndexed) X(WaitSemaphores) X(GetSemaphoreCounterValue)

struct Functions
{
#define NOBK_DECLARE(n) PFN_vk##n n = nullptr;
    NOBK_VK_FUNCTIONS(NOBK_DECLARE)
#undef NOBK_DECLARE
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
};

struct Slot
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* map = nullptr;
    uint64_t size = 0;
    uint64_t waitValue = 0; // the queue's timeline value after which the last draw that used this slot has run
};

struct Gpu
{
    std::mutex mutex; // the present may be called from more than one ReGPU thread (never at once, but be safe)
    bool failed = false, ready = false;
    Functions f;
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkSemaphore timeline = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory{};
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkSampler linear = VK_NULL_HANDLE, nearest = VK_NULL_HANDLE;
    VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkFormat pipelineFormat = VK_FORMAT_UNDEFINED;
    Slot slots[kFrames];
    uint32_t nextSlot = 0;
    int lastDrawSlot = -1; // the slot the previous call drew with (its wait value is learned at this call)
    std::atomic<uint64_t> calls{ 0 };
    std::shared_ptr<TextureData> white;
    // Textures released by the UI: freed once the queue is past the calls that could still use them.
    struct Retired
    {
        VkImage image;
        VkImageView view;
        VkDeviceMemory memory;
        VkDescriptorSet set;
        uint64_t call; // the call counter when the UI dropped it: that call and the ones before may still use it
    };
    std::mutex retired_mutex;
    std::vector<Retired> retired;
};
Gpu g_gpu;

std::mutex g_recording_mutex;
std::shared_ptr<const Recording> g_latest;
std::atomic<bool> g_capturing_thread{ false };

std::atomic<bool (*)(void*, uint32_t, uint32_t)> g_callback{ nullptr };
std::atomic<void*> g_callback_user{ nullptr };

TextureData::~TextureData()
{
    if (!image && !view && !memory && !set)
        return;
    std::lock_guard lock(g_gpu.retired_mutex);
    g_gpu.retired.push_back({ image, view, memory, set, g_gpu.calls.load() });
}

class OverlayDrawer final : public rex::ui::ImmediateDrawer
{
public:
    std::unique_ptr<rex::ui::ImmediateTexture> CreateTexture(uint32_t width, uint32_t height,
                                                             rex::ui::ImmediateTextureFilter filter, bool,
                                                             const uint8_t* data) override
    {
        if (!width || !height)
            return nullptr;
        auto t = std::make_shared<TextureData>();
        t->width = width;
        t->height = height;
        t->linear = filter == rex::ui::ImmediateTextureFilter::kLinear;
        t->rgba.assign(data ? data : nullptr, data ? data + size_t(width) * height * 4 : nullptr);
        if (!data)
            t->rgba.assign(size_t(width) * height * 4, 0xFF);
        return std::make_unique<OverlayTexture>(std::move(t));
    }

    void Begin(rex::ui::UIDrawContext& ctx, float coord_w, float coord_h) override
    {
        rex::ui::ImmediateDrawer::Begin(ctx, coord_w, coord_h);
        capturing_ = g_capturing_thread.load(std::memory_order_relaxed);
        batch_open_ = false;
        if (!capturing_)
            return; // only recordings are drawn (by the present)
        building_ = Recording{};
        building_.rt_w = ctx.render_target_width();
        building_.rt_h = ctx.render_target_height();
        building_.coord_w = coordinate_space_width();
        building_.coord_h = coordinate_space_height();
    }

    void BeginDrawBatch(const rex::ui::ImmediateDrawBatch& b) override
    {
        batch_open_ = false;
        if (!capturing_ || b.vertex_count <= 0)
            return;
        CapturedBatch& batch = building_.batches.emplace_back();
        batch.vertices.assign(b.vertices, b.vertices + b.vertex_count);
        if (b.indices && b.index_count > 0)
            batch.indices.assign(b.indices, b.indices + b.index_count);
        else
        {
            batch.indices.resize(size_t(b.vertex_count));
            for (int i = 0; i < b.vertex_count; ++i)
                batch.indices[size_t(i)] = uint16_t(i);
        }
        batch_open_ = true;
    }

    void Draw(const rex::ui::ImmediateDraw& draw) override
    {
        if (!capturing_ || !batch_open_ || draw.count <= 0 ||
            draw.primitive_type != rex::ui::ImmediatePrimitiveType::kTriangles)
            return;
        uint32_t l, t, w, h;
        if (!ScissorToRenderTarget(draw, l, t, w, h))
            return;
        std::shared_ptr<TextureData> tex;
        if (draw.texture)
            tex = static_cast<OverlayTexture*>(draw.texture)->data();
        building_.batches.back().draws.push_back(
            { uint32_t(draw.count), uint32_t(draw.index_offset), draw.base_vertex, std::move(tex), l, t, w, h });
    }

    void EndDrawBatch() override { batch_open_ = false; }

    void End() override
    {
        if (capturing_)
        {
            auto done = std::make_shared<const Recording>(std::move(building_));
            building_ = Recording{};
            std::lock_guard lock(g_recording_mutex);
            g_latest = std::move(done);
        }
        capturing_ = false;
        rex::ui::ImmediateDrawer::End();
    }

private:
    bool capturing_ = false;
    bool batch_open_ = false;
    Recording building_;
};

// ---- Replay ---------------------------------------------------------------------------------------

#define NOBK_CHECK(call, what)                                                                                       \
    do                                                                                                               \
    {                                                                                                                \
        const VkResult nobk_r = (call);                                                                              \
        if (nobk_r != VK_SUCCESS)                                                                                    \
        {                                                                                                            \
            REXLOG_ERROR("overlay: {} failed ({})", what, int(nobk_r));                                              \
            return false;                                                                                            \
        }                                                                                                            \
    } while (0)

// A memory type of the device with all of `flags` that `typeBits` allows (no fallback: the caller asks again).
bool FindMemoryType(uint32_t typeBits, VkMemoryPropertyFlags flags, uint32_t& index)
{
    const VkPhysicalDeviceMemoryProperties& m = g_gpu.memory;
    for (uint32_t i = 0; i < m.memoryTypeCount; i++)
        if ((typeBits & (1u << i)) && (m.memoryTypes[i].propertyFlags & flags) == flags)
        {
            index = i;
            return true;
        }
    return false;
}

bool AllocateFor(const VkMemoryRequirements& req, VkMemoryPropertyFlags want, VkMemoryPropertyFlags fallback,
                 VkDeviceMemory& memory)
{
    uint32_t type = 0;
    if (!FindMemoryType(req.memoryTypeBits, want, type) && !FindMemoryType(req.memoryTypeBits, fallback, type))
        return false;
    VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    return g_gpu.f.AllocateMemory(g_gpu.device, &ai, nullptr, &memory) == VK_SUCCESS;
}

// First use: the device's entry points, layouts, sampler, pool, shaders. Called with the mutex held.
bool InitGpu(const regpu::PresentOverlayVk& frame)
{
    Gpu& g = g_gpu;
    if (g.ready)
        return true;
    if (g.failed)
        return false;
    g.failed = true; // until everything below succeeded
    g.device = static_cast<VkDevice>(frame.device);
    g.physical = static_cast<VkPhysicalDevice>(frame.physicalDevice);
    g.timeline = reinterpret_cast<VkSemaphore>(frame.timeline);
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(frame.getInstanceProcAddr);
    if (!gipa || !g.device || !g.physical || !g.timeline)
        return false;
    auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(static_cast<VkInstance>(frame.instance), "vkGetDeviceProcAddr"));
    g.f.GetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        gipa(static_cast<VkInstance>(frame.instance), "vkGetPhysicalDeviceMemoryProperties"));
    if (!gdpa || !g.f.GetPhysicalDeviceMemoryProperties)
        return false;
    bool all = true;
#define NOBK_LOAD(n)                                                                                                 \
    g.f.n = reinterpret_cast<PFN_vk##n>(gdpa(g.device, "vk" #n));                                                    \
    if (!g.f.n)                                                                                                      \
    {                                                                                                                \
        REXLOG_ERROR("overlay: vk" #n " is missing (needs Vulkan 1.3)");                                             \
        all = false;                                                                                                 \
    }
    NOBK_VK_FUNCTIONS(NOBK_LOAD)
#undef NOBK_LOAD
    if (!all)
        return false;
    g.f.GetPhysicalDeviceMemoryProperties(g.physical, &g.memory);

    // Set 0 binding 0: the texture (the fragment shader's sampler2D).
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo dl{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    dl.bindingCount = 1;
    dl.pBindings = &binding;
    NOBK_CHECK(g.f.CreateDescriptorSetLayout(g.device, &dl, nullptr, &g.setLayout), "vkCreateDescriptorSetLayout");
    // The vertex shader's push constants: { vec2 scale; vec2 translate; }.
    const VkPushConstantRange push{ VK_SHADER_STAGE_VERTEX_BIT, 0, 4 * sizeof(float) };
    VkPipelineLayoutCreateInfo pl{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &g.setLayout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &push;
    NOBK_CHECK(g.f.CreatePipelineLayout(g.device, &pl, nullptr, &g.pipelineLayout), "vkCreatePipelineLayout");
    const VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxTextures };
    VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dp.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dp.maxSets = kMaxTextures;
    dp.poolSizeCount = 1;
    dp.pPoolSizes = &size;
    NOBK_CHECK(g.f.CreateDescriptorPool(g.device, &dp, nullptr, &g.pool), "vkCreateDescriptorPool");
    for (VkSampler* s : { &g.linear, &g.nearest })
    {
        VkSamplerCreateInfo si{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        si.magFilter = si.minFilter = s == &g.linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxLod = VK_LOD_CLAMP_NONE;
        si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
        NOBK_CHECK(g.f.CreateSampler(g.device, &si, nullptr, s), "vkCreateSampler");
    }
    VkShaderModuleCreateInfo sm{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    sm.codeSize = sizeof(kOverlayVertSpv);
    sm.pCode = kOverlayVertSpv;
    NOBK_CHECK(g.f.CreateShaderModule(g.device, &sm, nullptr, &g.vs), "vkCreateShaderModule(vertex)");
    sm.codeSize = sizeof(kOverlayFragSpv);
    sm.pCode = kOverlayFragSpv;
    NOBK_CHECK(g.f.CreateShaderModule(g.device, &sm, nullptr, &g.fs), "vkCreateShaderModule(fragment)");

    auto white = std::make_shared<TextureData>();
    white->width = white->height = 1;
    white->rgba.assign(4, 0xFF);
    g.white = std::move(white);
    g.failed = false;
    g.ready = true;
    REXLOG_INFO("overlay: ReGPU UI overlay ready (Vulkan)");
    return true;
}

// The pipeline for the swap chain's format (dynamic rendering: no render pass or framebuffer to rebuild with the swap
// chain, only a format change makes a new one). Changed only when the swap chain was just made again: ReGPU has the
// queue idle then, so the old pipeline is not in use.
bool EnsurePipeline(VkFormat format, bool idle)
{
    Gpu& g = g_gpu;
    if (g.pipeline && g.pipelineFormat == format)
        return true;
    if (g.pipeline && !idle)
        return false;
    if (g.pipeline)
        g.f.DestroyPipeline(g.device, g.pipeline, nullptr);
    g.pipeline = VK_NULL_HANDLE;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = g.vs;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = g.fs;
    stages[1].pName = "main";
    const VkVertexInputBindingDescription bind{ 0, sizeof(rex::ui::ImmediateVertex), VK_VERTEX_INPUT_RATE_VERTEX };
    const VkVertexInputAttributeDescription attrs[3] = {
        { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 },   // position
        { 1, 0, VK_FORMAT_R32G32_SFLOAT, 8 },   // uv
        { 2, 0, VK_FORMAT_R8G8B8A8_UNORM, 16 }, // colour
    };
    VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &bind;
    vi.vertexAttributeDescriptionCount = 3;
    vi.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = vp.scissorCount = 1; // (both dynamic)
    VkPipelineRasterizationStateCreateInfo rs{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    // Straight alpha over the picture, as the D3D12 overlay: colour by source alpha, alpha kept over.
    VkPipelineColorBlendAttachmentState att{};
    att.blendEnable = VK_TRUE;
    att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    att.colorBlendOp = VK_BLEND_OP_ADD;
    att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    att.alphaBlendOp = VK_BLEND_OP_ADD;
    att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = 1;
    cb.pAttachments = &att;
    const VkDynamicState dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo ds{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dynamic;
    VkPipelineRenderingCreateInfo rendering{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;
    VkGraphicsPipelineCreateInfo pi{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    pi.pNext = &rendering;
    pi.stageCount = 2;
    pi.pStages = stages;
    pi.pVertexInputState = &vi;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vp;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    pi.pColorBlendState = &cb;
    pi.pDynamicState = &ds;
    pi.layout = g.pipelineLayout;
    NOBK_CHECK(g.f.CreateGraphicsPipelines(g.device, VK_NULL_HANDLE, 1, &pi, nullptr, &g.pipeline), "vkCreateGraphicsPipelines");
    g.pipelineFormat = format;
    return true;
}

// Frees the textures the UI dropped once the queue is past every call that could still draw them: `doneCall` is the
// newest call whose commands the timeline value known to be reached covers. Called with the mutex held.
void FreeRetired(uint64_t doneCall)
{
    Gpu& g = g_gpu;
    std::vector<Gpu::Retired> done;
    {
        std::lock_guard lock(g.retired_mutex);
        std::erase_if(g.retired, [&](Gpu::Retired& r) {
            if (r.call > doneCall)
                return false;
            done.push_back(r);
            return true;
        });
    }
    for (const Gpu::Retired& r : done)
    {
        if (r.set)
            g.f.FreeDescriptorSets(g.device, g.pool, 1, &r.set);
        if (r.view)
            g.f.DestroyImageView(g.device, r.view, nullptr);
        if (r.image)
            g.f.DestroyImage(g.device, r.image, nullptr);
        if (r.memory)
            g.f.FreeMemory(g.device, r.memory, nullptr);
    }
}

void Barrier(VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 srcStages,
             VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStages, VkAccessFlags2 dstAccess)
{
    VkImageMemoryBarrier2 b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
    b.srcStageMask = srcStages;
    b.srcAccessMask = srcAccess;
    b.dstStageMask = dstStages;
    b.dstAccessMask = dstAccess;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    VkDependencyInfo di{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers = &b;
    g_gpu.f.CmdPipelineBarrier2(cb, &di);
}

// A slot's upload buffer (host-visible, coherent, mapped for good), at least `bytes` big. The slot's last use has run.
bool EnsureSlot(Slot& s, uint64_t bytes)
{
    Gpu& g = g_gpu;
    if (s.buffer && s.size >= bytes)
        return true;
    if (s.buffer)
    {
        g.f.DestroyBuffer(g.device, s.buffer, nullptr);
        g.f.FreeMemory(g.device, s.memory, nullptr); // (freeing unmaps it)
        s = Slot{};
    }
    const uint64_t size = std::max<uint64_t>(bytes * 2, kMinUpload);
    VkBufferCreateInfo bi{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    NOBK_CHECK(g.f.CreateBuffer(g.device, &bi, nullptr, &s.buffer), "vkCreateBuffer(upload)");
    VkMemoryRequirements req{};
    g.f.GetBufferMemoryRequirements(g.device, s.buffer, &req);
    const VkMemoryPropertyFlags hostCoherent = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!AllocateFor(req, hostCoherent, hostCoherent, s.memory))
    {
        REXLOG_ERROR("overlay: no host-visible coherent memory for the upload buffer");
        g.f.DestroyBuffer(g.device, s.buffer, nullptr);
        s = Slot{};
        return false;
    }
    void* mapped = nullptr;
    if (g.f.BindBufferMemory(g.device, s.buffer, s.memory, 0) != VK_SUCCESS ||
        g.f.MapMemory(g.device, s.memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
    {
        g.f.DestroyBuffer(g.device, s.buffer, nullptr);
        g.f.FreeMemory(g.device, s.memory, nullptr);
        s = Slot{};
        return false;
    }
    s.map = static_cast<uint8_t*>(mapped);
    s.size = size;
    return true;
}

// Creates a texture's GPU copy and records the upload of its pixels (from this frame's upload buffer) into the open
// buffer: the image ends in SHADER_READ_ONLY_OPTIMAL, its descriptor set written. The pixels are dropped on success.
bool EnsureTexture(VkCommandBuffer cb, TextureData& t, uint64_t& cursor, Slot& slot)
{
    Gpu& g = g_gpu;
    if (t.set)
        return true;
    const uint64_t bytes = uint64_t(t.width) * t.height * 4;
    cursor = (cursor + 255) & ~uint64_t(255);
    if (cursor + bytes > slot.size || t.rgba.size() < bytes)
        return false; // next frame
    // A failure part-way destroys what was made at once: no command of this frame refers to it yet.
    VkDescriptorSet set = VK_NULL_HANDLE;
    auto fail = [&]() {
        if (set)
            g.f.FreeDescriptorSets(g.device, g.pool, 1, &set);
        if (t.view)
            g.f.DestroyImageView(g.device, t.view, nullptr);
        if (t.image)
            g.f.DestroyImage(g.device, t.image, nullptr);
        if (t.memory)
            g.f.FreeMemory(g.device, t.memory, nullptr);
        t.view = VK_NULL_HANDLE;
        t.image = VK_NULL_HANDLE;
        t.memory = VK_NULL_HANDLE;
        return false;
    };
    VkImageCreateInfo ii{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R8G8B8A8_UNORM;
    ii.extent = { t.width, t.height, 1 };
    ii.mipLevels = ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (g.f.CreateImage(g.device, &ii, nullptr, &t.image) != VK_SUCCESS)
        return fail();
    VkMemoryRequirements req{};
    g.f.GetImageMemoryRequirements(g.device, t.image, &req);
    if (!AllocateFor(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, t.memory) ||
        g.f.BindImageMemory(g.device, t.image, t.memory, 0) != VK_SUCCESS)
        return fail();
    VkImageViewCreateInfo vi{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = t.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    if (g.f.CreateImageView(g.device, &vi, nullptr, &t.view) != VK_SUCCESS)
        return fail();
    VkDescriptorSetAllocateInfo ai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = g.pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &g.setLayout;
    if (g.f.AllocateDescriptorSets(g.device, &ai, &set) != VK_SUCCESS) // (the pool is full: kMaxTextures live textures)
        return fail();
    const VkDescriptorImageInfo info{ t.linear ? g.linear : g.nearest, t.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    w.dstSet = set;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &info;
    g.f.UpdateDescriptorSets(g.device, 1, &w, 0, nullptr); // (the set is new: no draw has it yet)

    std::memcpy(slot.map + cursor, t.rgba.data(), size_t(bytes));
    Barrier(cb, t.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = cursor;
    copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    copy.imageExtent = { t.width, t.height, 1 };
    g.f.CmdCopyBufferToImage(cb, slot.buffer, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    Barrier(cb, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    cursor += bytes;
    t.set = set;
    t.rgba.clear();
    t.rgba.shrink_to_fit();
    return true;
}

uint64_t UploadBytesNeeded(const Recording& rec)
{
    uint64_t bytes = 0;
    for (const CapturedBatch& b : rec.batches)
    {
        bytes += b.vertices.size() * sizeof(rex::ui::ImmediateVertex) + 16;
        bytes += b.indices.size() * sizeof(uint16_t) + 16;
        for (const CapturedDraw& d : b.draws)
            if (d.texture && !d.texture->set)
                bytes += uint64_t(d.texture->width) * d.texture->height * 4 + 256;
    }
    return bytes + 4096 + 256; // (+ the white texture)
}

bool Disabled()
{
    // [nobk-overlay] NOT REGPU_NO_OVERLAY: that one is ReGPU's own shader-compiler panel, which the games set to 1.
    static const bool off = [] {
        const char* v = std::getenv("NOBK_NO_UI_OVERLAY");
        return v && *v && *v != '0';
    }();
    return off;
}
} // namespace

void OverlayPresentVk(const regpu::PresentOverlayVk& frame)
{
    // The game decides whether anything is shown, and records the next frame on its UI thread. Asked on every present,
    // also when nothing can be drawn (it counts the presents and starts the capture).
    auto callback = g_callback.load();
    const bool wanted = !Disabled() && callback && callback(g_callback_user.load(), frame.width, frame.height);
    std::shared_ptr<const Recording> rec;
    {
        std::lock_guard lock(g_recording_mutex);
        if (!wanted)
            g_latest.reset(); // (dialogs closed: the next time one opens it starts from a fresh capture)
        rec = g_latest;
    }

    Gpu& g = g_gpu;
    if (!g.ready && (!rec || rec->batches.empty()))
        return; // nothing to draw and no state to keep: skip all work (the common case, F1 closed)
    std::lock_guard lock(g.mutex);
    if (!InitGpu(frame))
        return;
    const uint64_t call = g.calls.fetch_add(1) + 1;
    // The previous call's commands were submitted before this one began (ReGPU records and submits a present's buffer under
    // one lock): prevSubmitValue is theirs or newer, so the timeline reaching it means they have run.
    if (g.lastDrawSlot >= 0)
    {
        g.slots[g.lastDrawSlot].waitValue = std::max(g.slots[g.lastDrawSlot].waitValue, frame.prevSubmitValue);
        g.lastDrawSlot = -1;
    }
    {
        bool pending;
        {
            std::lock_guard rl(g.retired_mutex);
            pending = !g.retired.empty();
        }
        uint64_t reached = 0;
        if (pending && g.f.GetSemaphoreCounterValue(g.device, g.timeline, &reached) == VK_SUCCESS && reached >= frame.prevSubmitValue)
            FreeRetired(call - 1); // (calls up to the previous one are done)
    }
    if (!rec || rec->batches.empty() || !rec->rt_w || !rec->rt_h)
        return;

    const VkFormat format = VkFormat(frame.format);
    if (!EnsurePipeline(format, frame.swapchainRecreated))
        return;
    auto cb = static_cast<VkCommandBuffer>(frame.commandBuffer);

    // This frame's upload buffer, once the draw that last used it has run.
    const uint32_t slotIndex = g.nextSlot++ % kFrames;
    Slot& slot = g.slots[slotIndex];
    if (slot.waitValue)
    {
        const VkSemaphoreWaitInfo wi{ VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, nullptr, 0, 1, &g.timeline, &slot.waitValue };
        if (g.f.WaitSemaphores(g.device, &wi, 1000ull * 1000 * 1000) != VK_SUCCESS)
            return; // (the GPU is stuck or the device lost: draw nothing rather than overwrite a buffer in use)
    }
    if (!EnsureSlot(slot, UploadBytesNeeded(*rec)))
        return;
    g.lastDrawSlot = int(slotIndex); // (commands that read the slot's buffer are recorded from here on)
    uint64_t cursor = 0;

    // Textures first (copies, outside the rendering).
    if (!g.white->set)
        EnsureTexture(cb, *g.white, cursor, slot);
    for (const CapturedBatch& b : rec->batches)
        for (const CapturedDraw& d : b.draws)
            if (d.texture)
                EnsureTexture(cb, *d.texture, cursor, slot);
    if (!g.white->set)
        return;

    // The image comes in TRANSFER_DST_OPTIMAL (written by ReGPU's blits): to the colour attachment, and back.
    Barrier(cb, VkImage(frame.image), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

    VkRenderingAttachmentInfo color{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
    color.imageView = VkImageView(frame.imageView);
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; // over ReGPU's picture
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri{ VK_STRUCTURE_TYPE_RENDERING_INFO };
    ri.renderArea = { { 0, 0 }, { frame.width, frame.height } };
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &color;
    g.f.CmdBeginRendering(cb, &ri);
    g.f.CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipeline);
    // The recording was made for rec->rt_w x rec->rt_h; scale it to this swap chain.
    const float sx = float(frame.width) / float(rec->rt_w), sy = float(frame.height) / float(rec->rt_h);
    const VkViewport vp{ 0, 0, float(frame.width), float(frame.height), 0, 1 };
    g.f.CmdSetViewport(cb, 0, 1, &vp);
    // Vulkan's clip space has y down, as ImGui's: no flip (the D3D12 version flipped).
    const float ortho[4] = { 2.0f / rec->coord_w, 2.0f / rec->coord_h, -1.0f, -1.0f };
    g.f.CmdPushConstants(cb, g.pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(ortho), ortho);

    for (const CapturedBatch& b : rec->batches)
    {
        if (b.vertices.empty() || b.draws.empty())
            continue;
        const uint64_t vbytes = b.vertices.size() * sizeof(rex::ui::ImmediateVertex);
        const uint64_t ibytes = b.indices.size() * sizeof(uint16_t);
        const uint64_t voffset = (cursor + 15) & ~uint64_t(15);
        const uint64_t ioffset = (voffset + vbytes + 15) & ~uint64_t(15);
        if (ioffset + ibytes > slot.size)
            break;
        std::memcpy(slot.map + voffset, b.vertices.data(), size_t(vbytes));
        std::memcpy(slot.map + ioffset, b.indices.data(), size_t(ibytes));
        cursor = ioffset + ibytes;
        g.f.CmdBindVertexBuffers(cb, 0, 1, &slot.buffer, &voffset);
        g.f.CmdBindIndexBuffer(cb, slot.buffer, ioffset, VK_INDEX_TYPE_UINT16);
        for (const CapturedDraw& d : b.draws)
        {
            const TextureData& t = d.texture && d.texture->set ? *d.texture : *g.white;
            const int32_t x0 = std::clamp(int32_t(d.left * sx), 0, int32_t(frame.width));
            const int32_t y0 = std::clamp(int32_t(d.top * sy), 0, int32_t(frame.height));
            const int32_t x1 = std::clamp(int32_t((d.left + d.width) * sx + 0.5f), 0, int32_t(frame.width));
            const int32_t y1 = std::clamp(int32_t((d.top + d.height) * sy + 0.5f), 0, int32_t(frame.height));
            if (x1 <= x0 || y1 <= y0)
                continue;
            const VkRect2D rc{ { x0, y0 }, { uint32_t(x1 - x0), uint32_t(y1 - y0) } };
            g.f.CmdSetScissor(cb, 0, 1, &rc);
            g.f.CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipelineLayout, 0, 1, &t.set, 0, nullptr);
            g.f.CmdDrawIndexed(cb, d.count, 1, d.index_offset, d.base_vertex, 0);
        }
    }
    g.f.CmdEndRendering(cb);

    // Back to TRANSFER_DST_OPTIMAL for ReGPU's last barrier (to PRESENT_SRC_KHR) and the VR capture; the attachment
    // writes are made available to the transfer stage that barrier waits on.
    Barrier(cb, VkImage(frame.image), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
}
} // namespace glue2gpu

extern "C" rex::ui::ImmediateDrawer* mk9_regpu_create_overlay_drawer()
{
    return new glue2gpu::OverlayDrawer();
}

extern "C" void mk9_regpu_set_overlay_callback(bool (*callback)(void*, uint32_t, uint32_t), void* user)
{
    glue2gpu::g_callback_user.store(user);
    glue2gpu::g_callback.store(callback);
}

extern "C" void mk9_regpu_overlay_capture(rex::ui::ImmediateDrawer* drawer, uint32_t width, uint32_t height,
                                         void (*draw)(void*, rex::ui::UIDrawContext&), void* user)
{
    if (!drawer || !draw || !width || !height)
        return;
    rex::ui::AppUIDrawContext ctx(width, height);
    glue2gpu::g_capturing_thread.store(true, std::memory_order_relaxed);
    draw(user, ctx);
    glue2gpu::g_capturing_thread.store(false, std::memory_order_relaxed);
}

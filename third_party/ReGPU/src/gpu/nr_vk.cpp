// [nobk-nrvk] DLSS 5 neural rendering on Vulkan: the D3D12 regpu-nr.dll (port-kit/regpu/src/nr_dlss5_plugin.cpp) moved
// into ReGPU's Vulkan renderer, beside DLSS (dlss.cpp), after which it runs on the anti-aliased, full-size scene.
//
// NVIDIA has no public DLSS 5 interface (the feature is NVSDK_NGX_Feature_Reserved18) and NGX's core gives it only to
// the titles it was released for. As the community tools do (Veyra, RenoDX, reuc-recomp), NGX is started through the
// SDK as for DLSS, then the runtime nvngx_dlssnr.dll (beside the executable; shipped from dist-extra, owner's decision
// 26 Nov) is loaded here and its exported NVSDK_NGX_VULKAN_* entry points called directly. The runtime asks which module
// calls it and expects NGX's core: its GetModuleFileNameW import is pointed at a function that answers "nvngx.dll" for
// this module and the executable. Init gets the application id NGX's core passes it.
#include "gpu/nr_vk.h"

#if defined(_WIN32)
#include <windows.h>
#endif

#include <atomic>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>
#include <vector>

#include <nvsdk_ngx_vk.h>
#include <nvsdk_ngx_helpers_vk.h>

#include "log.h"

bool DlssInit(vk::Device& device);

namespace
{
constexpr NVSDK_NGX_Feature kFeature = NVSDK_NGX_Feature_Reserved18;
constexpr unsigned long long kCoreAppId = 0x0876232Cull;
constexpr uint32_t kFramesInFlight = 4;

#if defined(_WIN32)
HMODULE SelfModule()
{
    static HMODULE self = [] {
        HMODULE h = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&SelfModule), &h);
        return h;
    }();
    return self;
}

DWORD WINAPI RuntimeModuleName(HMODULE module, LPWSTR name, DWORD size)
{
    if (!module || (module != SelfModule() && module != GetModuleHandleW(nullptr)) || !name || !size)
        return GetModuleFileNameW(module, name, size);
    constexpr wchar_t core[] = L"nvngx.dll";
    constexpr DWORD length = DWORD(std::size(core) - 1);
    if (size <= length)
    {
        name[0] = 0;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return size;
    }
    wmemcpy(name, core, length + 1);
    return length;
}

bool RedirectImport(HMODULE module, const char* function, void* replacement)
{
    auto* base = reinterpret_cast<uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const uint32_t imageSize = nt->OptionalHeader.SizeOfImage;
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || dir.VirtualAddress >= imageSize)
        return false;
    for (auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
         reinterpret_cast<const uint8_t*>(desc + 1) <= base + imageSize && desc->Name; ++desc)
    {
        if (!desc->OriginalFirstThunk || desc->OriginalFirstThunk >= imageSize || !desc->FirstThunk || desc->FirstThunk >= imageSize)
            continue;
        const auto* lookup = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + desc->OriginalFirstThunk);
        auto* bound = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->FirstThunk);
        for (; reinterpret_cast<const uint8_t*>(lookup + 1) <= base + imageSize && lookup->u1.AddressOfData; ++lookup, ++bound)
        {
            if (IMAGE_SNAP_BY_ORDINAL64(lookup->u1.Ordinal) || lookup->u1.AddressOfData >= imageSize)
                continue;
            const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + lookup->u1.AddressOfData);
            const size_t room = imageSize - size_t(lookup->u1.AddressOfData) - offsetof(IMAGE_IMPORT_BY_NAME, Name);
            if (strnlen(byName->Name, room) == room || strcmp(byName->Name, function) != 0)
                continue;
            DWORD old = 0;
            if (!VirtualProtect(&bound->u1.Function, sizeof(void*), PAGE_READWRITE, &old))
                return false;
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&bound->u1.Function), replacement);
            VirtualProtect(&bound->u1.Function, sizeof(void*), old, &old);
            return true;
        }
    }
    return false;
}
#endif

const char* ResultName(NVSDK_NGX_Result r)
{
    switch (r)
    {
    case NVSDK_NGX_Result_Success: return "Success";
    case NVSDK_NGX_Result_FAIL_FeatureNotSupported: return "FeatureNotSupported";
    case NVSDK_NGX_Result_FAIL_PlatformError: return "PlatformError";
    case NVSDK_NGX_Result_FAIL_FeatureAlreadyExists: return "FeatureAlreadyExists";
    case NVSDK_NGX_Result_FAIL_FeatureNotFound: return "FeatureNotFound";
    case NVSDK_NGX_Result_FAIL_InvalidParameter: return "InvalidParameter";
    case NVSDK_NGX_Result_FAIL_NotInitialized: return "NotInitialized";
    case NVSDK_NGX_Result_FAIL_UnsupportedInputFormat: return "UnsupportedInputFormat";
    case NVSDK_NGX_Result_FAIL_MissingInput: return "MissingInput";
    case NVSDK_NGX_Result_FAIL_UnableToInitializeFeature: return "UnableToInitializeFeature";
    case NVSDK_NGX_Result_FAIL_OutOfDate: return "OutOfDate";
    case NVSDK_NGX_Result_FAIL_OutOfGPUMemory: return "OutOfGPUMemory";
    case NVSDK_NGX_Result_FAIL_UnsupportedFormat: return "UnsupportedFormat";
    case NVSDK_NGX_Result_FAIL_Denied: return "Denied";
    case NVSDK_NGX_Result_FAIL_NotImplemented: return "NotImplemented";
    default: return "error";
    }
}

struct Runtime
{
#if defined(_WIN32)
    HMODULE module = nullptr;
#endif
    NVSDK_NGX_Result(NVSDK_CONV* init)(unsigned long long, const wchar_t*, VkInstance, VkPhysicalDevice, VkDevice, PFN_vkGetInstanceProcAddr,
        PFN_vkGetDeviceProcAddr, NVSDK_NGX_Version, const NVSDK_NGX_Parameter*) = nullptr;
    NVSDK_NGX_Result(NVSDK_CONV* create)(VkDevice, VkCommandBuffer, NVSDK_NGX_Feature, NVSDK_NGX_Parameter*, NVSDK_NGX_Handle**) = nullptr;
    NVSDK_NGX_Result(NVSDK_CONV* evaluate)(VkCommandBuffer, const NVSDK_NGX_Handle*, const NVSDK_NGX_Parameter*, PFN_NVSDK_NGX_ProgressCallback) = nullptr;
    NVSDK_NGX_Result(NVSDK_CONV* release)(NVSDK_NGX_Handle*) = nullptr;
    NVSDK_NGX_Result(NVSDK_CONV* deviceExtensions)(VkInstance, VkPhysicalDevice, const NVSDK_NGX_FeatureDiscoveryInfo*, uint32_t*,
        VkExtensionProperties**) = nullptr;
};

struct State
{
    bool tried = false, ready = false;
    vk::Device* device = nullptr;
    Runtime rt;
    std::wstring dir;
    NVSDK_NGX_Parameter* createParams = nullptr;
    NVSDK_NGX_Parameter* evalParams = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;
    uint32_t width = 0, height = 0;
    int preset = 0;
    uint32_t failedWidth = 0, failedHeight = 0;
    int failedPreset = 0;
    struct Old { NVSDK_NGX_Handle* handle; uint64_t evaluations; };
    std::vector<Old> retired;
    uint64_t evaluations = 0;
} g;

template <class T>
bool Bind(T& function, const char* name)
{
#if defined(_WIN32)
    function = reinterpret_cast<T>(GetProcAddress(g.rt.module, name));
#endif
    if (!function)
        Log("dlss5: nvngx_dlssnr.dll has no %s export (not a DLSS 5 runtime?)", name);
    return function != nullptr;
}

NVSDK_NGX_Result NVSDK_CONV ScalingRatio(NVSDK_NGX_Parameter* p)
{
    if (p)
        NVSDK_NGX_Parameter_SetF(p, "DLSSNR.ScalingRatio", 1.0f);
    return NVSDK_NGX_Result_Success;
}

void ReleaseRetired(bool all)
{
    for (size_t i = 0; i < g.retired.size();)
    {
        if (all || g.evaluations - g.retired[i].evaluations >= kFramesInFlight)
        {
            g.rt.release(g.retired[i].handle);
            g.retired.erase(g.retired.begin() + ptrdiff_t(i));
        }
        else
            ++i;
    }
}

NVSDK_NGX_Resource_VK Resource(const vk::Image& image, uint32_t width, uint32_t height, bool readWrite)
{
    const VkImageAspectFlags aspect = image.aspects & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageSubresourceRange range{ aspect, 0, 1, 0, 1 };
    (void)width, (void)height;
    return NVSDK_NGX_Create_ImageView_Resource_VK(image.view, image.image, range, image.desc.format, image.desc.width, image.desc.height, readWrite);
}

void SetResource(NVSDK_NGX_Parameter* p, const char* name, NVSDK_NGX_Resource_VK* resource, uint32_t width, uint32_t height)
{
    const std::string base = name;
    NVSDK_NGX_Parameter_SetVoidPointer(p, name, resource);
    NVSDK_NGX_Parameter_SetUI(p, (base + "SubrectBaseX").c_str(), 0);
    NVSDK_NGX_Parameter_SetUI(p, (base + "SubrectBaseY").c_str(), 0);
    NVSDK_NGX_Parameter_SetUI(p, (base + "SubrectWidth").c_str(), width);
    NVSDK_NGX_Parameter_SetUI(p, (base + "SubrectHeight").c_str(), height);
}

bool CreateFeature(VkCommandBuffer cb, uint32_t width, uint32_t height, int preset)
{
    if (g.feature)
    {
        g.retired.push_back({ g.feature, g.evaluations });
        g.feature = nullptr;
    }
    NVSDK_NGX_Parameter* p = g.createParams;
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_CreationNodeMask, 1);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_VisibilityNodeMask, 1);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_Width, width);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_Height, height);
    for (const char* w : { "DLSSNR.Width", "DLSSNR.InputWidth", "DLSSNR.OutputWidth", "DLSSNR.Output.Width" })
        NVSDK_NGX_Parameter_SetUI(p, w, width);
    for (const char* h : { "DLSSNR.Height", "DLSSNR.InputHeight", "DLSSNR.OutputHeight", "DLSSNR.Output.Height" })
        NVSDK_NGX_Parameter_SetUI(p, h, height);
    NVSDK_NGX_Parameter_SetUI(p, "DLSSNR.Upscaling", 0);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.Scale", 1.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.ScalingRatio", 1.0f);
    NVSDK_NGX_Parameter_SetVoidPointer(p, "DLSSNRComputeScalingRatioCallback", reinterpret_cast<void*>(&ScalingRatio));
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.Hint.Render.Preset", preset);
    NVSDK_NGX_Parameter_SetI(p, NVSDK_NGX_Parameter_PerfQualityValue, 1);
    const NVSDK_NGX_Result r = g.rt.create(g.device->device, cb, kFeature, p, &g.feature);
    if (NVSDK_NGX_FAILED(r) || !g.feature)
    {
        g.feature = nullptr;
        g.failedWidth = width, g.failedHeight = height, g.failedPreset = preset;
        Log("dlss5: could not start at %ux%u: %s (%08X)%s", width, height, ResultName(r), unsigned(r),
            r == NVSDK_NGX_Result_FAIL_FeatureNotSupported || r == NVSDK_NGX_Result_FAIL_UnableToInitializeFeature
                ? " - this nvngx_dlssnr.dll may not support this GPU (NVIDIA's own build needs an RTX 50)" : "");
        return false;
    }
    g.width = width, g.height = height, g.preset = preset;
    Log("dlss5: running at %ux%u (%s model, Vulkan)", width, height, preset == 1 ? "full" : "fast");
    return true;
}
}

int NrVkPreset()
{
#if defined(_WIN32)
    // GetEnvironmentVariable, not getenv: the CRT keeps its own copy, and the glue sets it with SetEnvironmentVariableA.
    char v[8] = {};
    const DWORD n = GetEnvironmentVariableA("REGPU_NR_PRESET", v, sizeof(v));
    if (!n || n >= sizeof(v))
        return 0;
    const int preset = atoi(v);
    return preset == 1 || preset == 2 ? preset : 0;
#else
    return 0;
#endif
}

bool NrVkInit(vk::Device& device)
{
    if (g.tried)
        return g.ready;
    g.tried = true;
    g.device = &device;
#if defined(_WIN32)
    if (!DlssInit(device))
    {
        Log("dlss5: needs DLSS (NGX) first: off");
        return false;
    }
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (wchar_t* slash = wcsrchr(exe, L'\\'))
        *slash = 0;
    g.dir = exe;
    const std::wstring file = g.dir + L"\\nvngx_dlssnr.dll";
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        Log("dlss5: nvngx_dlssnr.dll not found beside the game: DLSS 5 off (it comes with the game: reinstall or update)");
        return false;
    }
    g.rt.module = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!g.rt.module)
    {
        Log("dlss5: nvngx_dlssnr.dll could not be loaded (Windows error %lu)", GetLastError());
        return false;
    }
    bool ok = Bind(g.rt.init, "NVSDK_NGX_VULKAN_Init_Ext2") && Bind(g.rt.create, "NVSDK_NGX_VULKAN_CreateFeature1") &&
              Bind(g.rt.evaluate, "NVSDK_NGX_VULKAN_EvaluateFeature") && Bind(g.rt.release, "NVSDK_NGX_VULKAN_ReleaseFeature");
    g.rt.deviceExtensions = reinterpret_cast<decltype(g.rt.deviceExtensions)>(
        GetProcAddress(g.rt.module, "NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements"));
    if (ok && !RedirectImport(g.rt.module, "GetModuleFileNameW", reinterpret_cast<void*>(&RuntimeModuleName)))
    {
        Log("dlss5: nvngx_dlssnr.dll: its GetModuleFileNameW import was not found (unknown runtime build)");
        ok = false;
    }
    if (!ok)
        return false;
    // What the runtime wants of the device (logged; ReGPU's device has NGX's two, vk::Device::ngx).
    if (g.rt.deviceExtensions)
    {
        NVSDK_NGX_FeatureDiscoveryInfo info{};
        info.SDKVersion = NVSDK_NGX_Version_API;
        info.FeatureID = kFeature;
        info.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Application_Id;
        info.Identifier.v.ApplicationId = kCoreAppId;
        info.ApplicationDataPath = g.dir.c_str();
        uint32_t count = 0;
        VkExtensionProperties* props = nullptr;
        const NVSDK_NGX_Result r = g.rt.deviceExtensions(device.instance, device.physical, &info, &count, &props);
        std::string names;
        for (uint32_t i = 0; NVSDK_NGX_SUCCEED(r) && props && i < count; i++)
            names += std::string(i ? ", " : "") + props[i].extensionName;
        Log("dlss5: the runtime asks for device extensions (%s): %s", ResultName(r), names.empty() ? "none" : names.c_str());
    }
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_AllocateParameters(&g.createParams)) || !g.createParams ||
        NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_AllocateParameters(&g.evalParams)) || !g.evalParams)
    {
        Log("dlss5: NGX parameter blocks could not be allocated");
        return false;
    }
    const NVSDK_NGX_Result r = g.rt.init(kCoreAppId, g.dir.c_str(), device.instance, device.physical, device.device, vkGetInstanceProcAddr,
        vkGetDeviceProcAddr, NVSDK_NGX_Version_API, nullptr);
    if (NVSDK_NGX_FAILED(r))
    {
        Log("dlss5: nvngx_dlssnr.dll could not start on Vulkan (%s, %08X)", ResultName(r), unsigned(r));
        return false;
    }
    g.ready = true;
    Log("dlss5: nvngx_dlssnr.dll loaded (Vulkan)");
    return true;
#else
    return false;
#endif
}

bool NrVkEvaluate(VkCommandBuffer cb, const NrVkFrame& f)
{
    if (!g.ready)
        return false;
    ++g.evaluations;
    ReleaseRetired(false);
    const int preset = NrVkPreset();
    if (!preset)
        return false;
    if (!g.feature || g.width != f.width || g.height != f.height || g.preset != preset)
    {
        if (g.failedWidth == f.width && g.failedHeight == f.height && g.failedPreset == preset)
            return false;
        if (!CreateFeature(cb, f.width, f.height, preset))
            return false;
    }
    NVSDK_NGX_Resource_VK color = Resource(*f.color, f.width, f.height, false), output = Resource(*f.output, f.width, f.height, true),
                          depth = Resource(*f.depth, f.renderWidth, f.renderHeight, false),
                          motion = Resource(*f.motion, f.renderWidth, f.renderHeight, false);
    NVSDK_NGX_Parameter* p = g.evalParams;
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_CreationNodeMask, 1);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_VisibilityNodeMask, 1);
    SetResource(p, "DLSSNR.Color", &color, f.width, f.height);
    SetResource(p, "DLSSNR.Output", &output, f.width, f.height);
    SetResource(p, "DLSSNR.Depth", &depth, f.renderWidth, f.renderHeight);
    SetResource(p, "DLSSNR.MVec", &motion, f.renderWidth, f.renderHeight);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.JitterOffsetX", 0.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.JitterOffsetY", 0.0f);
    const float toColorX = f.renderWidth ? float(f.width) / float(f.renderWidth) : 1.0f;
    const float toColorY = f.renderHeight ? float(f.height) / float(f.renderHeight) : 1.0f;
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.MVecScaleX", f.motionScaleX * toColorX);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.MVecScaleY", f.motionScaleY * toColorY);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.DepthInverted", f.depthInverted ? 1 : 0);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.Reset", f.reset ? 1 : 0);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.Enabled", 1);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.Intensity", 1.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.GlobalToneStrength", 1.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.LocalToneStrength", 1.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.LocalStructureStrength", 1.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.SkinStructureStrength", 1.0f);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.UseAutoMask", 0);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.MaskBlendMode", 0);
    NVSDK_NGX_Parameter_SetUI(p, "DLSSNR.Style", 0);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.UICorrection", 0);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.ScalingRatio", 1.0f);
#if defined(_WIN32)
    // REGPU_NR_PARAMS (live, for tuning): "Name=value;Name=value" sets DLSSNR.<Name> as a float after the defaults above
    // (e.g. GlobalToneStrength=0.5;Intensity=0.8). Names with I: prefix are ints (I:Style=1).
    {
        char buf[512] = {};
        const DWORD n = GetEnvironmentVariableA("REGPU_NR_PARAMS", buf, sizeof(buf));
        static std::string lastParams;
        if (n && n < sizeof(buf))
        {
            std::string all(buf);
            if (all != lastParams)
                Log("dlss5: REGPU_NR_PARAMS %s", all.c_str()), lastParams = all;
            size_t at = 0;
            while (at < all.size())
            {
                size_t end = all.find(';', at);
                if (end == std::string::npos)
                    end = all.size();
                const std::string item = all.substr(at, end - at);
                const size_t eq = item.find('=');
                if (eq != std::string::npos)
                {
                    std::string name = item.substr(0, eq);
                    const bool integer = name.rfind("I:", 0) == 0;
                    if (integer)
                        name = name.substr(2);
                    const std::string full = "DLSSNR." + name;
                    if (integer)
                        NVSDK_NGX_Parameter_SetI(p, full.c_str(), atoi(item.c_str() + eq + 1));
                    else
                        NVSDK_NGX_Parameter_SetF(p, full.c_str(), float(atof(item.c_str() + eq + 1)));
                }
                at = end + 1;
            }
        }
    }
#endif
    const NVSDK_NGX_Result r = g.rt.evaluate(cb, g.feature, p, nullptr);
    if (NVSDK_NGX_FAILED(r))
    {
        static int logged = 0;
        if (logged++ < 3)
            Log("dlss5: evaluate failed: %s (%08X)", ResultName(r), unsigned(r));
        return false;
    }
    static bool first = true;
    if (first)
        Log("dlss5: first frame evaluated (%ux%u, depth/motion %ux%u)", f.width, f.height, f.renderWidth, f.renderHeight), first = false;
    return true;
}

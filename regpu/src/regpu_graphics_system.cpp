// rexgpu-regpu for UEFA Champions League 2006-2007: ReGPU (braaap-stututu/ReGPU main, Vulkan only) behind ReXGlue's
// GPU plugin interface. From Euro 2008's glue (itself MK9's, from Glue2GPU's plugin, MIT) without the D3D12-only
// pieces: the D3D12 ImGui overlay (on Vulkan: overlay_vk.cpp through Host::presentOverlayVk, our ReGPU patch
// [nobk-overlay]), the first-start boot screen (Host::bootScreenSized / bootScreenEnd are MK9 patches), neural
// rendering and frame generation. Live settings (frame rate, upscaler, filtering, MSAA, resolution) are read at every
// swap (Host::onSwap) from the game's uefa0607_* settings.
#include "regpu_graphics_system.h"
#include "stack_dump.h"
#include "overlay_vk.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>  // CommandLineToArgvW

#include <rex/cvar.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/mmio_handler.h>
#include <rex/system/thread_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>
#include <rex/system/xvideo.h>
#include <rex/ui/window.h>

#include <regpu/driver.h>
#include <regpu/regpu.h>

// [utf8] ReXGlue's cvars hold UTF-8; a std::string turned into a path is read in the ANSI code page, so a folder
// such as "D:\Yeni klasör" became "D:\Yeni klasÃ¶r" (a player, 28 Nov: shader cache in a second folder).
static std::filesystem::path PathFromUtf8(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n > 0 ? n : 0), L'\0');
    if (n > 0)
        MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return std::filesystem::path(w);
}

#ifdef NOBK_PGO_GENERATE // [pgo] clang's profile runtime (CMake NOBK_PGO=generate)
extern "C" int __llvm_profile_write_file(void);
extern "C" void __llvm_profile_reset_counters(void);
#endif

// Settings ReXGlue's own GPU plugin (rexgpu-xenos) defines; with this plugin loaded instead they
// would be unknown. The launcher passes all three.
REXCVAR_DEFINE_BOOL(vsync, true, "Display", "Wait for the display's refresh (ReGPU)");
REXCVAR_DEFINE_INT32(anisotropic_override, -1, "Display",
                     "Texture filtering: -1 the game's, 0 off, 1-5 1x-16x anisotropic (ReGPU)");
REXCVAR_DEFINE_INT32(resolution_scale, 1, "Display",
                     "Drawing size: 1 1280x720, 2 2560x1440, 3 3840x2160 (ReGPU)");

std::vector<regpu::ScannedShader> UclStaticShaders(); // [uclboot] uefa0607_static_shaders.cpp
bool UclStaticShadersSaved();
void UclBootArtStart(); // uefa0607_boot_screen.cpp
bool UclBootScreen(const wchar_t* title, uint32_t done, uint32_t total, std::vector<uint8_t>& rgba); // uefa0607_boot_screen.cpp
extern const char kUclPipelineSeed[];  // regpu\seed\pipelines.manifest, compiled in (CMakeLists.txt)

namespace glue2gpu
{
namespace
{
constexpr uint32_t kRegisterBase = 0x7FC80000;

rex::memory::Memory* g_memory = nullptr;
rex::runtime::FunctionDispatcher* g_dispatcher = nullptr;
rex::system::KernelState* g_kernel = nullptr;

// ReGPU's threads (vblank interrupt, command processor) are guest threads.
std::mutex g_threadsMutex;
std::vector<rex::system::object_ref<rex::system::XHostThread>> g_threads;

std::atomic<bool> g_running{ false };
std::atomic<uint64_t> g_swapCount{ 0 };

// "--name=value" from the command line ("" when absent): these settings are registered after
// ReXGlue parsed it.
std::string StartingFlag(const char* name)
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::string value;
    const std::wstring prefix = L"--" + std::wstring(name, name + strlen(name)) + L"=";
    for (int i = 1; argv && i < argc; i++)
        if (std::wstring_view(argv[i]).rfind(prefix, 0) == 0)
            for (const wchar_t* p = argv[i] + prefix.size(); *p; p++)
                value += char(*p);
    LocalFree(argv);
    return value;
}

uint32_t Alloc(bool physical, uint32_t size, uint32_t align)
{
    if (!physical)
        return g_memory->SystemHeapAlloc(size, align);
    // The 0xA0000000 view (64 KB pages), where ReGPU expects physical memory.
    constexpr uint32_t kPage = 64 * 1024;
    auto* heap = g_memory->LookupHeapByType(true, kPage);
    const uint32_t base = heap->heap_base();
    uint32_t address = 0;
    if (!heap->AllocRange(base, base + heap->heap_size() - 1, (size + kPage - 1) & ~(kPage - 1),
                          std::max(align, kPage),
                          rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit,
                          rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite,
                          /*top_down=*/true, &address))
    {
        REXLOG_ERROR("regpu: physical alloc of {:#x} bytes (align {:#x}) failed", size, align);
        return 0;
    }
    REXLOG_INFO("regpu: physical alloc {:#x} bytes at {:08X}", size, address);
    return address;
}

void CreateThread(const char* name, void (*body)(PPCContext&))
{
    auto* thread = new rex::system::XHostThread(g_kernel, 128 * 1024, 0, [body]() {
        body(*rex::system::XThread::GetCurrentThread()->thread_state()->context());
        return 0;
    });
    thread->set_name(name);
    thread->Create();
    std::lock_guard lock(g_threadsMutex);
    g_threads.emplace_back(thread);
}

uint32_t CurrentPcr()
{
    return rex::system::XThread::GetCurrentThread()->pcr_ptr();
}

// ReGPU sets r3/r4 (source, user data); ExecuteInterrupt takes the dispatcher's lock itself.
void GuestCall(PPCContext& ctx, uint32_t address)
{
    auto* thread = rex::system::XThread::GetCurrentThread();
    uint64_t args[] = { ctx.r3.u64, ctx.r4.u64 };
    g_dispatcher->ExecuteInterrupt(thread->thread_state(), address, args, 2);
}

// GLUE2GPU_WRITEBACK: which resolves are also written to guest memory, for titles that read them
// on the CPU. "some" (default): an image the first time it is resolved and again after 60 frames
// without it; "all" (deferred), "now", "none".
regpu::Writeback ResolveWriteback(const regpu::ResolveCopy& copy)
{
    static const std::string mode = std::getenv("GLUE2GPU_WRITEBACK") ? std::getenv("GLUE2GPU_WRITEBACK") : "some";
    regpu::Writeback w;
    if (mode == "none")
        return w;
    if (mode == "some")
    {
        static std::mutex mutex;
        static std::unordered_map<uint64_t, uint64_t> lastSeen;  // image -> swap of its last resolve
        const uint64_t key = uint64_t(copy.base) << 32 ^ uint64_t(copy.width) << 18 ^ uint64_t(copy.height) << 6 ^
                             copy.format ^ (copy.depth ? 1ull << 63 : 0);
        const uint64_t now = g_swapCount.load(std::memory_order_relaxed);
        std::lock_guard lock(mutex);
        auto [it, fresh] = lastSeen.try_emplace(key, now);
        const bool stale = !fresh && now - it->second > 60;
        it->second = now;
        if (!fresh && !stale)
            return w;
    }
    w.mode = mode == "now" ? regpu::Writeback::Mode::Now : regpu::Writeback::Mode::Deferred;
    return w;
}

void InterruptLockAcquire(int) {}
void InterruptLockRelease() {}

// The title paces itself by VdQueryVideoMode's refresh rate (video_mode_refresh_rate);
// ReGPU's vblank follows it.
void RefreshRateLoop()
{
    while (g_running)
    {
        rex::system::X_VIDEO_MODE mode;
        rex::kernel::xboxkrnl::VdQueryVideoMode(&mode);
        regpu::driver::SetRefreshRate(std::max(1.0, double(float(mode.refresh_rate))));
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

void SetSwitchDefault(const char* name, bool env_too)
{
    if (std::getenv(name))
        return;
    if (env_too)
        _putenv_s(name, "1");
    regpu::driver::SetSwitch(name, true);
}

// F1 > SETTINGS > Upscaling (the cvar uefa0607_upscaler), read every frame: ReGPU switches the upscaler and
// its quality without a restart. DLSS / FSR 3 come from regpu-upscalers.dll; without it, or on a GPU without DLSS,
// ReGPU falls back to FSR 1. GLUE2GPU_UPSCALER (a test switch) wins.
// F1 > SETTINGS > Frame rate / VSync (uefa0607_frame_rate, the SDK's vsync), read every
// frame: ReGPU's frame cap follows them live (the game's video mode refresh follows the same row, RefreshRateLoop).
// [snapindex] trunc / floor / frac of a value that should be a whole number but comes out a hair under it on the PC
// (Xenos arithmetic and interpolation land on the integer). Two cases in UCL 06-07 (13 Dec):
// - the pitch pixel shader (520093298a053239) truncs an interpolated cell number (the same integer at the three
//   corners) and reads the cell's atlas offset from a 2048x2 RGBA32F table: the neighbouring cell on some pixels,
//   horizontal streaks on the grass (ps edit "r3.z = round(r3.z)" A/B);
// - the player vertex shaders turn a bone number into a row of the 256x128 bone texture with
//   trunc(bone * (1/bones per row)): 0.99999994 instead of 1 gave the row above, a wrong bone, legs merged.
// In shaders that use these, from the game's code on, trunc/floor/frac take their argument snapped to the nearest
// whole number when within 1e-5 of it (for large values within 4 float steps, |v| * 4.8e-7; the first form,
// 1e-5 * |v|, snapped any value above 50000), and pixel shader inputs are snapped the same way. A value moved by 1e-5
// is not visible. Which shaders: [snapscope] below. UEFA0607_NO_SNAP=1: off (A/B).
const char* kNobkSnap =
    "float NobkSnap(float v) { float r = round(v); return abs(v - r) <= max(1e-5, abs(v) * 4.8e-7) ? r : v; }\n"
    "float2 NobkSnap(float2 v) { float2 r = round(v); return abs(v - r) <= max(1e-5, abs(v) * 4.8e-7) ? r : v; }\n"
    "float3 NobkSnap(float3 v) { float3 r = round(v); return abs(v - r) <= max(1e-5, abs(v) * 4.8e-7) ? r : v; }\n"
    "float4 NobkSnap(float4 v) { float4 r = round(v); return abs(v - r) <= max(1e-5, abs(v) * 4.8e-7) ? r : v; }\n"
    "#define NobkTrunc(v) trunc(NobkSnap(v))\n"
    "#define NobkFloor(v) floor(NobkSnap(v))\n"
    "#define NobkFrac(v) frac(NobkSnap(v))\n";

uint32_t RewriteShader(uint64_t hash, std::string& hlsl, bool pixel)
{
    // [nocull] Vertex shaders that read a texture (the bone matrices of players, referees, keepers) get tag bit 31: their
    // draws are not culled (ReGPU [nobk-tagnocull]). The player mesh has one leg mirrored, wound the other way; with
    // back-face culling that leg vanished in the main pass (its shadow had both). UEFA0607_CULL_SKINNED=1: cull (A/B).
    uint32_t tagBits = 0;
    static const bool cullSkinned = std::getenv("UEFA0607_CULL_SKINNED") != nullptr;
    if (!pixel && !cullSkinned && hlsl.find(", false, true, regLod") != std::string::npos)
        tagBits = 0x80000000u;
    // [idxswz] A/B (13 Dec evening): UEFA0607_IDX_SWIZZLE=yxwz|wzyx reorders the 8_8_8_8 bone indices of skinned vertex
    // shaders (arms and torsos bent while one-bone parts look right: indices paired with the wrong weights?).
    if (tagBits)
        if (const char* swz = std::getenv("UEFA0607_IDX_SWIZZLE"); swz && std::strlen(swz) == 4)
            for (size_t at = hlsl.find(", 6, false, false) * 1;"); at != std::string::npos; at = hlsl.find(", 6, false, false) * 1;", at + 1))
            {
                const size_t end = at + std::strlen(", 6, false, false) * 1;");
                hlsl.insert(end, std::string(" t = t.") + swz + ";");
                REXLOG_INFO("glue2gpu: [idxswz] vertex shader {:016x}: bone indices .{}", hash, swz);
            }
    // [qpatch] (14 Dec) The goal nets are tessellated quad patches (primitive 0x12; ReGPU [nobk-qpatch] expands each
    // patch into a grid whose vertex ids carry the patch index and the grid step). The net's vertex shader reads the
    // patch index in r0.x and its (u, v) in r0.yz, as the Xenos tessellator sets them, and r1.x = 0 (edge swizzle).
    // Without it the nets were not drawn at all (only their five back ropes). UEFA0607_QPATCH_VS=hash,... adds shaders.
    bool qpatch = false;
    if (!pixel)
    {
        char name[17];
        std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(hash));
        static const std::string extra = std::getenv("UEFA0607_QPATCH_VS") ? std::getenv("UEFA0607_QPATCH_VS") : "";
        const size_t at = hlsl.find("r0.x = float(vindex);");
        if (at != std::string::npos && (std::strcmp(name, "4526d0dd8623e330") == 0 || extra.find(name) != std::string::npos))
        {
            hlsl.insert(at + std::strlen("r0.x = float(vindex);"),
                " if (vindex & 0x40000000u) { const float qn = float(((vindex >> 16) & 15u) + 1u);"
                " r0 = float4(float(vindex & 0xFFFFu), float((vindex >> 20) & 31u) / qn, float((vindex >> 25) & 31u) / qn, 0);"
                " r1.x = 0; }");
            qpatch = true;
            REXLOG_INFO("glue2gpu: [qpatch] vertex shader {:016x}: tessellated quad patch inputs", hash);
        }
    }
    if (qpatch)
        tagBits |= 1u; // the HLSL path (the direct SPIR-V translation would skip this edit)
    static const bool off = std::getenv("UEFA0607_NO_SNAP") != nullptr;
    static const bool offVs = std::getenv("UEFA0607_NO_SNAP_VS") != nullptr, offPs = std::getenv("UEFA0607_NO_SNAP_PS") != nullptr;
    if (off || (pixel ? offPs : offVs))
        return tagBits;
    // [snapscope] (13 Dec 20:30-21:35) Only the shaders that need it. Snapping every shader with a trunc/floor/frac
    // emptied the stands on Vulkan (UEFA0607_NO_SNAP=1 brought them back): the stadium's pixel shader
    // (5005d105158e1c3d: stands, seats and the crowd on them, found with a live tint) truncs its cell numbers like the
    // pitch does, but its numbers sit just under the whole number on purpose, and the skinned crowd people's vertex
    // shaders (3 vertex fetches) lost them too (A/B with UEFA0607_NO_SNAP_VS / _PS). Kept: the players' skinned vertex
    // shaders (three bone rows, texel offsets 0.5/1.5/2.5, 5+ vertex fetches) and the pitch's pixel shader
    // (520093298a053239; more hashes in UEFA0607_SNAP_PS, comma-separated). UEFA0607_SNAP_ALL=1: the old behaviour.
    static const bool all = std::getenv("UEFA0607_SNAP_ALL") != nullptr;
    if (!pixel && !all)
    {
        if (hlsl.find("float2(1.5, 0.5)") == std::string::npos)
            return tagBits;
        size_t fetches = 0;
        for (size_t at = hlsl.find("VFetch(95,", hlsl.find("void GuestVS(")); at != std::string::npos; at = hlsl.find("VFetch(95,", at + 1))
            fetches++;
        if (fetches < 5)
            return tagBits;
    }
    if (pixel && !all)
    {
        char name[17];
        std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(hash));
        static const std::string extra = std::getenv("UEFA0607_SNAP_PS") ? std::getenv("UEFA0607_SNAP_PS") : "";
        // [snapgoal] (14 Dec) c9c9277bb2049398 = stadium objects drawn from an atlas the same way (goal posts and the track behind
        // the goal, found with a live tint): unsnapped, posts came out black and speckled and the track in horizontal streaks.
        // [snapstadium] (14 Dec 07:50) the stadium shader 5005d105158e1c3d after all (stands, ad boards, the blue fascias: a ps
        // edit showing frac(cell number) speckled between 0 and 0.9999 per pixel, i.e. the numbers straddle the whole number
        // on the PC; unsnapped: dark noisy ad boards, blocky fascias, flickering stands), the goal-mouth / pitch-wear decal
        // a5c73fba26262d14 (a dark blocky patch in front of the goal) and the LED band b0a600f7dfe167cf. With the crowd
        // atlas fixed ([nobk-reglod]) the stands stay full with them snapped (13 Dec they emptied; checked 14 Dec 07:45).
        static const char* const kSnapPs[] = { "520093298a053239", "c9c9277bb2049398", "5005d105158e1c3d", "a5c73fba26262d14",
            "b0a600f7dfe167cf" };
        bool listed = extra.find(name) != std::string::npos;
        for (const char* h : kSnapPs)
            listed = listed || std::strcmp(name, h) == 0;
        if (!listed)
            return tagBits;
    }
    // The game's code: main for a pixel shader, GuestVS (and the wrapper after it) for a vertex shader.
    const size_t start = hlsl.find(pixel ? "float4 main(VSOut input)" : "void GuestVS(");
    if (start == std::string::npos)
        return tagBits;
    size_t changed = 0;
    for (const char* op : { "trunc(", "floor(", "frac(" })
    {
        const std::string from = op;
        const std::string to = from == "trunc(" ? "NobkTrunc(" : from == "floor(" ? "NobkFloor(" : "NobkFrac(";
        for (size_t at = hlsl.find(from, start); at != std::string::npos; at = hlsl.find(from, at + to.size()))
        {
            const char before = at ? hlsl[at - 1] : ' ';
            if (std::isalnum(static_cast<unsigned char>(before)) || before == '_' ||
                hlsl.compare(at, 18, "floor(input.pos.xy") == 0) // ReGPU's own preamble: left alone
            {
                at += from.size();
                continue;
            }
            hlsl.replace(at, from.size(), to);
            changed++;
        }
    }
    if (!changed)
        return tagBits;
    if (pixel)
    {
        // Pixel shader inputs too, after the last input load ("float4 rN = input.o[N];").
        size_t last = std::string::npos;
        for (size_t at = hlsl.find("= input.o[", start); at != std::string::npos; at = hlsl.find("= input.o[", at + 1))
            last = at;
        if (last != std::string::npos)
        {
            const size_t eol = hlsl.find('\n', last);
            std::string snaps;
            for (size_t at = hlsl.find("    float4 r", start); at != std::string::npos && at < eol; at = hlsl.find("    float4 r", at + 1))
            {
                const size_t eq = hlsl.find(" = input.o[", at);
                if (eq == std::string::npos || eq > hlsl.find('\n', at))
                    continue;
                const std::string reg = hlsl.substr(at + 11, eq - (at + 11));
                snaps += "    " + reg + " = NobkSnap(" + reg + ");\n";
            }
            if (eol != std::string::npos)
                hlsl.insert(eol + 1, snaps);
        }
    }
    hlsl.insert(start, kNobkSnap);
    static std::atomic<int> logged{ 0 };
    if (logged.fetch_add(1) < 40)
        REXLOG_INFO("glue2gpu: [snapindex] {} shader {:016x}: {} trunc/floor/frac snapped", pixel ? "pixel" : "vertex", hash, changed);
    return 1u | tagBits; // (a tag: the HLSL path, not the direct SPIR-V translation, which would skip this edit)
}

void ApplyFrameRateSetting()
{
    static std::string last;
    const std::string fr = rex::cvar::GetFlagByName("uefa0607_frame_rate");
    const std::string vs = rex::cvar::GetFlagByName("vsync");
    if (fr.empty() || fr + "/" + vs == last)
        return;
    last = fr + "/" + vs;
    const int fps = std::clamp(std::atoi(fr.c_str()), 30, 240);
    regpu::SetFrameLimit(uint32_t(fps), vs != "false");
    REXLOG_INFO("glue2gpu: frame rate {} (vsync {})", fps, vs);
}

void ApplyUpscalerSetting()
{
    if (std::getenv("GLUE2GPU_UPSCALER"))
        return;
    static std::string last = "\x01";
    const auto unquoted = [](std::string v) {
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
            v = v.substr(1, v.size() - 2);
        return v;
    };
    std::string value = unquoted(rex::cvar::GetFlagByName("uefa0607_upscaler"));
    // [nrvk] DLSS5 NR (F1 row, uefa0607_neural off / on = fast / full): ReGPU's nr_vk.cpp reads REGPU_NR_PRESET (2 fast,
    // 1 full) every frame. It runs after DLSS / DLAA, so with Upscaling Off it gets DLAA underneath (as the D3D12 ports).
    const std::string neural = unquoted(rex::cvar::GetFlagByName("uefa0607_neural"));
    const char* preset = neural == "full" ? "1" : neural == "on" ? "2" : nullptr;
    if (preset && (value.empty() || value == "off" || value.rfind("fsr", 0) == 0))
        value = "dlaa";
    const std::string key = value + "+ms" + std::to_string(regpu::GetConfig().msaa) + "+nr" + (preset ? preset : "0");  // [livemsaa] (upscaling waits for MSAA off)
    if (key == last)
        return;
    last = key;
    SetEnvironmentVariableA("REGPU_NR_PRESET", preset);   // (only when it changes: regpuctl's env can A/B it meanwhile)
    using Up = regpu::Config::Upscaler;
    struct Mode { const char* name; Up upscaler; uint32_t quality; };
    static const Mode modes[] = { { "dlaa", Up::Dlss, 0 }, { "dlss_quality", Up::Dlss, 1 }, { "dlss_balanced", Up::Dlss, 2 },
        { "dlss_performance", Up::Dlss, 3 }, { "fsr_native", Up::Fsr3, 0 }, { "fsr_quality", Up::Fsr3, 1 },
        { "fsr_balanced", Up::Fsr3, 2 }, { "fsr_performance", Up::Fsr3, 3 }, { "fsr1_quality", Up::Fsr1, 1 },
        { "fsr1_balanced", Up::Fsr1, 2 }, { "fsr1_performance", Up::Fsr1, 3 } };
    regpu::Config& config = regpu::GetConfig();
    config.upscaler = Up::Off;
    config.quality = 1;
    for (const Mode& m : modes)
        if (value == m.name)
        {
            config.upscaler = m.upscaler;
            config.quality = m.quality;
        }
    // ReGPU's temporal path (motion vectors in a second, single-sample target) does not mix with MSAA: the setting
    // turns MSAA off, which applies after a restart; until then no upscaling.
    if (config.upscaler != Up::Off && config.msaa > 1)
    {
        config.upscaler = Up::Off;
        REXLOG_INFO("glue2gpu: upscaling {} waits for anti-aliasing to turn off (MSAA {}x is on)", value, config.msaa);
        return;
    }
    REXLOG_INFO("glue2gpu: upscaling {}{}", config.upscaler == Up::Off ? "off" : value,
                preset ? (preset[0] == '1' ? ", DLSS5 NR full" : ", DLSS5 NR fast") : "");
}
// [liveaniso] F1 > SETTINGS > Texture filtering, read every frame like the upscaler (owner, 27 Nov: no restart):
// ReGPU writes the new samplers into the next bank and the draws switch to it (renderer.cpp SamplerTable()).
void ApplyTextureFiltering()
{
    static std::string last = "\x01";
    const std::string aniso = rex::cvar::GetFlagByName("anisotropic_override");
    if (aniso == last)
        return;
    const bool first = last == "\x01";
    last = aniso;
    const int level = aniso.empty() ? -1 : std::atoi(aniso.c_str());
    regpu::SetAnisotropy(level <= 0 ? level : 1 << (level - 1));
    if (!first)
        REXLOG_INFO("glue2gpu: texture filtering {} (live)", aniso);
}
// [deck1610] The output for a window narrower than 16:9 (the Steam Deck's 1280x800 screen): as tall as the window's
// shape needs, so ReGPU draws the 16:9 picture in the middle with black bars (Config::RenderSize: never narrower than
// 16:9) instead of the swap chain stretching it to 16:10 (owner, 30 Nov: "the picture looks squeezed from the
// sides"). 16:9 and wider windows keep the size asked for.
HWND g_fit_window = nullptr;
void FitToWindow(uint32_t& w, uint32_t& h)
{
    RECT c{};
    if (!g_fit_window || !GetClientRect(g_fit_window, &c) || c.right <= 0 || c.bottom <= 0 || !w || !h)
        return;
    const uint64_t cw = uint64_t(c.right), ch = uint64_t(c.bottom);
    if (cw * 9 >= ch * 16) // 16:9 or wider
        return;
    const uint32_t tall = uint32_t(uint64_t(w) * ch / cw) & ~1u;
    if (tall > h)
    {
        REXLOG_INFO("glue2gpu: the window is {}x{} (narrower than 16:9): output {}x{}, the 16:9 picture between bars",
                    c.right, c.bottom, w, tall);
        h = tall;
    }
}

// [livemsaa] [liveres] F1 > SETTINGS > Anti-aliasing and Resolution while the game runs (owner, 27 Nov: no restart):
// regpu::SetMsaa / SetOutputSize, which the renderer takes at the start of its next frame (the GPU idle).
void ApplyLiveRender()
{
    const auto unquoted = [](std::string v) {
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
            v = v.substr(1, v.size() - 2);
        return v;
    };
    static std::string lastMsaa = "\x01", lastRender = "\x01";
    // [deckmsaa] Under Wine (the Steam Deck) anti-aliasing stays off: switching it on rebuilds every pipeline, which
    // vkd3d-proton does slowly, and the game froze (owner, 30 Nov: 2x from F1, no way back).
    static const bool wine = [] {
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        return nt && GetProcAddress(nt, "wine_get_version") != nullptr;
    }();
    const std::string msaa = wine ? std::string("1") : unquoted(rex::cvar::GetFlagByName("uefa0607_msaa"));
    if (msaa != lastMsaa)
    {
        const bool first = lastMsaa == "\x01";
        lastMsaa = msaa;
        const int n = std::atoi(msaa.c_str());
        if (!first)
        {
            regpu::SetMsaa(n == 2 || n == 4 || n == 8 ? uint32_t(n) : 1u);
            REXLOG_INFO("glue2gpu: anti-aliasing {} (live)", msaa);
        }
    }
    const std::string render = unquoted(rex::cvar::GetFlagByName("uefa0607_render"));
    if (render != lastRender)
    {
        const bool first = lastRender == "\x01";
        lastRender = render;
        uint32_t w = 0, h = 0;
        if (render == "720p") { w = 1280; h = 720; }
        else if (render == "1080p") { w = 1920; h = 1080; }
        else if (render == "1440p") { w = 2560; h = 1440; }
        else if (render == "4k") { w = 3840; h = 2160; }
        if (!first && w)
        {
            FitToWindow(w, h);
            regpu::SetOutputSize(w, h);
            REXLOG_INFO("glue2gpu: resolution {} ({}x{}, live)", render, w, h);
        }
    }
}
// Every swap (Host::onSwap, the renderer's thread): the live settings, at most every 250 ms (cvar reads take a lock).
void ApplyLiveSettings()
{
    static auto last = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::milliseconds(250))
        return;
    last = now;
    ApplyUpscalerSetting();
    ApplyFrameRateSetting();
    ApplyTextureFiltering();
    ApplyLiveRender();
}
}  // namespace

ReGpuGraphicsSystem::~ReGpuGraphicsSystem() { Shutdown(); }

X_STATUS ReGpuGraphicsSystem::SetupPresentation(rex::ui::WindowedAppContext*)
{
    // ReGPU creates its device in regpu::Start(), which needs Host filled (SetupGuestGpu).
    presentation_ = true;
    return X_STATUS_SUCCESS;
}

void ReGpuGraphicsSystem::FillHost()
{
    regpu::Host& host = regpu::GetHost();
    host.base = g_memory->virtual_membase();
    host.physicalSection = nullptr;
    // [physview] ReGPU reads and writes guest physical memory (0xA0000000-0xBFFFFFFF) through ReXGlue's physical view,
    // committed and read-write from start to end (Memory::Initialize pre-commits it), not through the game's
    // 0xA0000000 view: its pages stay no-access where the game allocated from 0xC0000000 / 0xE0000000, and an IM_LOAD
    // from such memory crashed the command processor at the first match load (13 Dec). Our ReGPU patch [nobk-physview].
    host.physicalBase = g_memory->physical_membase();
    host.alloc = Alloc;
    host.createThread = CreateThread;
    host.currentPcr = CurrentPcr;
    host.guestCall = GuestCall;
    host.interruptLockAcquire = InterruptLockAcquire;
    host.interruptLockRelease = InterruptLockRelease;
    host.logThreadStacks = LogThreadStacks;
    host.resolveWriteback = ResolveWriteback;
    host.rewriteShader = RewriteShader; // [snapindex]
    // [nobk-overlay] The F1 panel, toasts and the FPS corner (ReXApp ImGui) drawn into ReGPU's swap chain image.
    host.presentOverlayVk = [](const regpu::PresentOverlayVk& frame) { OverlayPresentVk(frame); };
    host.onSwap = [](uint64_t frame) {
        g_swapCount.store(frame, std::memory_order_relaxed);
        ApplyLiveSettings();
    };
    // Pipelines seen on other PCs: built as soon as their shaders exist (REGPU_NO_SEED_PIPELINES=1: off).
    if (kUclPipelineSeed[0])
        host.pipelineSeed = [] { return kUclPipelineSeed; };
    // [uclboot] fast first start (NEW_PORT.md section 5): every shader of the game files (uefa0607_static_shaders.cpp),
    // compiled behind the boot screen made from the player's intro movie (uefa0607_boot_screen.cpp).
    host.staticShaders = UclStaticShaders;
    host.staticShadersSaved = UclStaticShadersSaved;
    host.bootScreen = UclBootScreen;
    UclBootArtStart();
    // [nrpresent] DLSS5 NR on the finished picture, after the game's own post-processing (ReGPU NrFrontBuffer): on the
    // scene image it barely showed (owner, 17 Dec: "it only changes the shadows"). As before: regpuctl "switch REGPU_NR_AT_PRESENT 0".
    if (!GetEnvironmentVariableA("REGPU_NR_AT_PRESENT", nullptr, 0))
        _putenv_s("REGPU_NR_AT_PRESENT", "1");   // the CRT's copy too: ReGPU's switches read getenv()
}

X_STATUS ReGpuGraphicsSystem::SetupGuestGpu(rex::runtime::FunctionDispatcher* dispatcher,
                                            rex::system::KernelState* kernel_state)
{
    g_dispatcher = dispatcher;
    g_memory = dispatcher->memory();
    g_kernel = kernel_state;
    FillHost();

    for (const char* name : { "vsync", "anisotropic_override", "resolution_scale" })
        if (const std::string v = StartingFlag(name); !v.empty())
            rex::cvar::SetFlagByName(name, v);

    regpu::Config& config = regpu::GetConfig();
    // 60 fps with vsync until the frame rate setting (uefa0607_frame_rate) is read at the first swap.
    config.vsync = rex::cvar::GetFlagByName("vsync") != "false";
    config.maxFps = config.vsync ? 60 : 1000;
    const int scale = std::clamp(std::atoi(rex::cvar::GetFlagByName("resolution_scale").c_str()), 1, 3);
    config.width = 1280 * uint32_t(scale);
    config.height = 720 * uint32_t(scale);
    if (const char* res = std::getenv("GLUE2GPU_RES"))
        std::sscanf(res, "%ux%u", &config.width, &config.height);
    if (const char* up = std::getenv("GLUE2GPU_UPSCALER"))
    {
        const std::string u = up;
        config.upscaler = u == "fsr1" ? regpu::Config::Upscaler::Fsr1 : regpu::Config::Upscaler::Off;
    }
    config.windowTitle = L"UEFA Champions League 2006-2007";
    // Present in ReXGlue's window (input, focus, fullscreen stay ReXGlue's).
    if (!std::getenv("GLUE2GPU_OWN_WINDOW"))
        if (auto* runtime = rex::Runtime::instance(); runtime && runtime->display_window())
            config.hostWindow = runtime->display_window()->GetNativeWindowHandle();
    g_fit_window = HWND(config.hostWindow);
    if (RECT c{}; g_fit_window && GetClientRect(g_fit_window, &c))
        REXLOG_INFO("glue2gpu: the game window is {}x{}", c.right, c.bottom);
    if (!std::getenv("GLUE2GPU_RES"))
        FitToWindow(config.width, config.height);
    if (cacheRoot_.empty())
        if (const std::string root = rex::cvar::GetFlagByName("cache_root"); !root.empty())
            cacheRoot_ = PathFromUtf8(root);
    // Not beside the exe: updates replace it. The game's userdata\cache.
    if (cacheRoot_.empty())
        if (const std::string user = rex::cvar::GetFlagByName("user_data_root"); !user.empty())
            cacheRoot_ = PathFromUtf8(user) / "cache";
    if (!cacheRoot_.empty())
        config.userDir = cacheRoot_ / "regpu";
    {
        const std::string aniso = rex::cvar::GetFlagByName("anisotropic_override");
        const int level = aniso.empty() ? -1 : std::atoi(aniso.c_str());
        regpu::SetAnisotropy(level <= 0 ? level : 1 << (level - 1));
    }
    {
        // Anti-aliasing (uefa0607_msaa: 1 off, 2, 4, 8): ReGPU draws the game's render targets
        // multisampled and resolves them; it drops to the most the graphics card supports.
        const int samples = std::atoi(rex::cvar::GetFlagByName("uefa0607_msaa").c_str());
        config.msaa = (samples == 2 || samples == 4 || samples == 8) ? uint32_t(samples) : 1u;
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        if (nt && GetProcAddress(nt, "wine_get_version") && config.msaa != 1) // [deckmsaa]
        {
            REXLOG_INFO("glue2gpu: anti-aliasing off under Wine (setting {})", samples);
            config.msaa = 1;
        }
    }

    g_memory->AddVirtualMappedRange(kRegisterBase, 0xFFFF0000, 0x0000FFFF, this,
                                    reinterpret_cast<rex::runtime::MMIOReadCallback>(ReadRegisterThunk),
                                    reinterpret_cast<rex::runtime::MMIOWriteCallback>(WriteRegisterThunk));

    // ReGPU switches Glue2GPU turns on for ReXGlue ports (each can be set to 0 in the environment).
    // Console behaviour: resolves into the image's own base, gamma-encoded fetches and resolves of
    // k_8_8_8_8_GAMMA, vertex fetches not bounded by the fetch constant's size, filtering from the
    // fetch constant, fences written when the command processor reaches them.
    // [noimport] Vertex data is copied, guest memory is not imported (REGPU_NO_HOST_IMPORT, our ReGPU patch
    // [nobk-noimport]). With the import (VK_EXT_external_memory_host over the 512 MB of guest physical memory, from the
    // game's 0xA0000000 view or ReXGlue's physical view alike) every run ended with VK_ERROR_DEVICE_LOST at the second
    // frame on the RTX 3070 (driver 621.47), even with REGPU_NO_GPU_WORK; without it the game runs (13 Dec A/B,
    // GRAPHICS.md 1). REGPU_NO_HOST_IMPORT=0 tries the import.
    if (!std::getenv("REGPU_NO_HOST_IMPORT"))
        _putenv_s("REGPU_NO_HOST_IMPORT", "1");
    // [fullhash] Without the import every vertex range is copied, and ReGPU checks one past 16 KB for changes with 16
    // samples only (renderer.cpp UploadGuest: the full hash is for the mapped case). The game rewrites large vertex
    // ranges each frame (player meshes, crowd): with samples the copies went stale, players looked one-legged and the
    // stands streaky (13 Dec). Every range is hashed in full. REGPU_UPLOAD_FULL_HASH_KB set by hand wins.
    if (std::getenv("REGPU_NO_HOST_IMPORT") && std::string(std::getenv("REGPU_NO_HOST_IMPORT")) != "0" && !std::getenv("REGPU_UPLOAD_FULL_HASH_KB"))
        _putenv_s("REGPU_UPLOAD_FULL_HASH_KB", "1048576");
    SetSwitchDefault("REGPU_RESOLVE_IMAGE_BASE", true);
    SetSwitchDefault("REGPU_TEXTURE_GAMMA", true);
    SetSwitchDefault("REGPU_RESOLVE_GAMMA", false);
    SetSwitchDefault("REGPU_NO_FETCH_BOUNDS", false);
    SetSwitchDefault("REGPU_ANISO_FROM_FETCH", false);
    // UEFA0607_NO_EARLY_FENCES=1: fences only after the host GPU read the draws' data (A/B for player poses).
    if (!std::getenv("UEFA0607_NO_EARLY_FENCES"))
        SetSwitchDefault("REGPU_EARLY_FENCES", true);
    // Performance: draws translated on a thread of their own; one sample per 2D fetch.
    // [pieces] (BF:BC, GRAPHICS.md 9-10): with 8+ hardware threads the draws are cut into pieces translated
    // on 4 workers (REGPU_DRAW_WORKERS) instead of one draw thread; GLUE2GPU_DRAW_THREAD=1 forces the draw thread.
    // Measured 1 Dec: the pool never went parallel in Euro 2008 ("segments ... (0 parallel)") and the cutscene limit
    // was the game's own 40 fps wait, so the draw thread stays the default; UEFA0607_PIECES=1 turns the pool on.
    const bool pieces = std::getenv("UEFA0607_PIECES") && std::thread::hardware_concurrency() >= 8 &&
                        !std::getenv("GLUE2GPU_DRAW_THREAD") && !std::getenv("REGPU_DRAW_THREAD");
    if (pieces)
    {
        if (!std::getenv("REGPU_DRAW_WORKERS"))
            _putenv_s("REGPU_DRAW_WORKERS", "4");
        REXLOG_INFO("glue2gpu: draw pieces on {} workers", std::getenv("REGPU_DRAW_WORKERS"));
    }
    else if (!std::getenv("GLUE2GPU_NO_DRAW_THREAD") && !std::getenv("REGPU_DRAW_THREAD"))
        _putenv_s("REGPU_DRAW_THREAD", "1");
    if (!std::getenv("GLUE2GPU_NO_LEAN_FETCH") && !std::getenv("REGPU_LEAN_FETCH"))
        _putenv_s("REGPU_LEAN_FETCH", "1");
    // Shaders and pipelines build in the background; a draw whose pipeline isn't ready yet is
    // skipped until the game has settled, then waited for (no lost one-time draws).
    SetSwitchDefault("REGPU_ASYNC_SHADERS", false);
    SetSwitchDefault("REGPU_ASYNC_PIPELINES", false);
    if (!std::getenv("GLUE2GPU_SETTLED_SKIP"))
        SetSwitchDefault("REGPU_NO_SETTLED_SKIP", false);
    SetSwitchDefault("REGPU_NO_TILE_MERGE", false);
    // [deckperf] Under Wine / Proton (the Steam Deck) or with REGPU_PERF: every 5 s the busiest threads in the log
    // ("perf: busy threads"), to see which one holds the frame rate back (30-45 fps in the menus on the Deck).
    {
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        const bool wine = nt && GetProcAddress(nt, "wine_get_version") != nullptr;
        if (wine || std::getenv("REGPU_PERF"))
            std::thread([] {
                LogBusyThreads(1.0); // (the first call only takes the starting times)
                for (;;)
                {
                    std::this_thread::sleep_for(std::chrono::seconds(5));
                    LogBusyThreads(5.0);
                }
            }).detach();
    }

    REXLOG_INFO("glue2gpu: ReGPU {}x{}, vsync {}, cache {}", config.width, config.height, config.vsync,
                reinterpret_cast<const char*>(config.userDir.u8string().c_str())); // [utf8] run.log is UTF-8
#ifdef NOBK_PGO_GENERATE
    // [pgo] Profile-guided build, first stage: counters reset NOBK_PGO_START s in (past boot and menus) and
    // written NOBK_PGO_SECONDS later, since a profiled run usually ends with the game closed by force.
    std::thread([] {
        const auto secs = [](const char* name, int fallback) {
            const char* v = std::getenv(name);
            return std::chrono::seconds(v ? std::atoi(v) : fallback);
        };
        std::this_thread::sleep_for(secs("NOBK_PGO_START", 70));
        __llvm_profile_reset_counters();
        REXLOG_INFO("pgo: counting from now");
        std::this_thread::sleep_for(secs("NOBK_PGO_SECONDS", 60));
        REXLOG_INFO("pgo: profile written ({})", __llvm_profile_write_file());
    }).detach();
#endif
    regpu::Start();
    started_ = true;
    g_running = true;
    std::thread(RefreshRateLoop).detach();
    return X_STATUS_SUCCESS;
}

uint32_t ReGpuGraphicsSystem::ReadRegisterThunk(void*, ReGpuGraphicsSystem*, uint32_t addr)
{
    return regpu::driver::ReadRegister((addr & 0xFFFF) >> 2);
}

void ReGpuGraphicsSystem::WriteRegisterThunk(void*, ReGpuGraphicsSystem*, uint32_t addr, uint32_t value)
{
    regpu::driver::WriteRegister((addr & 0xFFFF) >> 2, value);
}

void ReGpuGraphicsSystem::SetInterruptCallback(uint32_t callback, uint32_t user_data)
{
    regpu::driver::SetInterruptCallback(callback, user_data);
}

void ReGpuGraphicsSystem::InitializeRingBuffer(uint32_t ptr, uint32_t size_log2)
{
    regpu::driver::InitializeRingBuffer(ptr, size_log2);
}

void ReGpuGraphicsSystem::EnableReadPointerWriteBack(uint32_t ptr, uint32_t block_size_log2)
{
    regpu::driver::EnableReadPointerWriteBack(ptr, block_size_log2);
}

void ReGpuGraphicsSystem::InitializeShaderStorage(const std::filesystem::path& cache_root, uint32_t, bool)
{
    cacheRoot_ = cache_root;
}

void ReGpuGraphicsSystem::Shutdown()
{
    if (!started_)
        return;
    started_ = false;
    g_running = false;
    regpu::SaveCaches();
}
}  // namespace glue2gpu

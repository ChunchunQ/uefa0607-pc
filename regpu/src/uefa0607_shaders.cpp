// UEFA Champions League 2006-2007 on ReGPU Direct3D 12: the game's own shader and draw fixes.
// [snapindex] came over from the Vulkan glue (regpu_vulkan\src\regpu_graphics_system.cpp); the Vulkan-only edits
// ([nocull], [qpatch], [idxswz]) stay behind: the D3D12 ReGPU draws the nets itself ([tess]).
#include "uefa0607_shaders.h"

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <rex/logging.h>

#define UCL_NR_AFTER_PS "baecc6ec7c05b197" // [nrlate] the match picture's last full-screen pass before the HUD (capture 25 Dec, draw #769 reads the resolved scene)

namespace
{
// [snapindex] (from the Vulkan glue, 13-14 Dec; kept on D3D12, UEFA0607_NO_SNAP=1 compares) trunc / floor / frac of a value that should be a whole number but comes out a hair under it on the PC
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

uint32_t UclRewriteShaderImpl(uint64_t hash, std::string& hlsl, bool pixel)
{
    uint32_t tagBits = 0;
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
    return tagBits;
}

}  // namespace

uint32_t UclRewriteShader(uint64_t hash, std::string& hlsl, bool pixel) { return UclRewriteShaderImpl(hash, hlsl, pixel); }

// [nrlate] DLSS5 NR runs right after the game's last full-screen pass before the HUD, on the picture as the player sees it
// (GRAPHICS.md 51; on Vulkan it was [nrpresent]). The pass's pixel shader(s): found with `capture` (the last prim 8 draw that
// reads the scene before the HUD). UEFA0607_NR_AFTER_PS=hash,hash adds more; none known: NR on the scene, as before.
bool UclNeuralAfterDraw(uint64_t, uint64_t ps)
{
    static const char* const kAfter[] = { UCL_NR_AFTER_PS };
    static const std::string extra = std::getenv("UEFA0607_NR_AFTER_PS") ? std::getenv("UEFA0607_NR_AFTER_PS") : "";
    char name[17];
    std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(ps));
    for (const char* h : kAfter)
        if (*h && std::strcmp(h, name) == 0)
            return true;
    return !extra.empty() && extra.find(name) != std::string::npos;
}

void UclOnSwap(uint64_t) {}

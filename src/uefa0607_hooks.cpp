// Game-side hooks for UEFA Champions League 2006-2007 (EU v2). Each one is declared in
// config/uefa0607_overrides.toml with its reason.

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>

REXCVAR_DEFINE_INT32(uefa0607_os_reserve_mb, 32, "Game",
                     "Memory the game is told the console's system keeps (MB). The game sizes its last heap "
                     "from the free memory it is told; without this reserve it took all of it and the first "
                     "match crashed while loading (13 Dec 2026)")
    .range(0, 128);

// [memstat] sub_823A4518 (GlobalMemoryStatus) right after its MmQueryStatistics call (0x823A453C): r1+80 holds the
// X_MM_QUERY_STATISTICS_RESULT, +12 = title.available_pages. The SDK reports 512 MB minus what the game has
// taken, a real console about 32 MB less (its system share). The game sizes its last heap as "free memory minus a
// margin" (95 MB on the first run), so with the SDK's figure the margin was gone and the GPU buffers allocated while
// a match loads (0x30000 each) failed: "PhysicalHeap::Alloc unable to alloc physical memory" -> crash.
void UclMemoryStatusHook(PPCRegister& r1) {
  auto* rt = rex::Runtime::instance();
  auto* memory = rt ? rt->memory() : nullptr;
  if (!memory) return;
  auto* p = memory->TranslateVirtual<uint32_t*>(r1.u32 + 80 + 12);
  const uint32_t avail = __builtin_bswap32(*p);
  const uint32_t reserve = uint32_t(REXCVAR_GET(uefa0607_os_reserve_mb)) * 256;  // 4 KB pages
  const uint32_t now = avail > reserve ? avail - reserve : 0;
  *p = __builtin_bswap32(now);
  static std::atomic<int> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 4)
    REXLOG_INFO("[memstat] free memory told to the game: {} MB -> {} MB (system reserve {} MB)", avail / 256,
                now / 256, reserve / 256);
}

// ---- diagnostics: who allocates physical memory (XPhysicalAlloc wrapper sub_823A6080) ------------------------
#include <map>
#include <string>
#include <mutex>

REXCVAR_DEFINE_BOOL(uefa0607_trace_physalloc, false, "Game",
                    "Diagnostics of the match-load memory problem (13 Dec): allocation, texture and asset-load traces");

// At 0x823A6084 (after mflr r12): r3 = size, r6 = protect, r12 = caller's return address.
void UclPhysAllocTraceHook(PPCRegister& r3, PPCRegister& r6, PPCRegister& r12) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc)) return;
  static std::mutex mu;
  static std::map<uint32_t, std::pair<uint32_t, uint64_t>> calls;  // caller -> (count, bytes)
  std::lock_guard<std::mutex> lock(mu);
  auto& c = calls[r12.u32];
  c.first++;
  c.second += r3.u32;
  if (c.first <= 3 || (c.first % 50) == 0)
    REXLOG_INFO("[physalloc] caller {:08X}: size {:#x} protect {:#x} (call {}, {} MB so far)", r12.u32, r3.u32,
                r6.u32, c.first, c.second >> 20);
}

// The game's XMemAlloc (sub_821A7D00) after "mflr r12; bl __savegpr" (0x821A7D08): r3 = size, r4 = XALLOC
// attributes, r12 = caller.
// Only big physical blocks (>= 64 KB) are logged.
void UclXMemAllocTraceHook(PPCRegister& r3, PPCRegister& r4, PPCRegister& r12) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc) || r3.u32 < 0x10000) return;
  static std::mutex mu;
  static std::map<uint32_t, std::pair<uint32_t, uint64_t>> calls;
  std::lock_guard<std::mutex> lock(mu);
  auto& c = calls[r12.u32];
  c.first++;
  c.second += r3.u32;
  if (c.first <= 3 || (c.first % 50) == 0)
    REXLOG_INFO("[xmemalloc] caller {:08X}: size {:#x} attr {:#010x} (call {}, {} MB so far)", r12.u32, r3.u32,
                r4.u32, c.first, c.second >> 20);
}

// D3D texture creation (sub_822EDF50: 0x34-byte header + base / mip memory through XMemAlloc) after its prologue
// (0x822EDF58): r3..r8 = width, height, depth?, levels, usage, format (as passed), r12 = caller.
void UclCreateTextureTraceHook(PPCRegister& r3, PPCRegister& r4, PPCRegister& r5, PPCRegister& r6,
                               PPCRegister& r7, PPCRegister& r8, PPCRegister& r12) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc)) return;
  static std::mutex mu;
  static std::map<uint32_t, uint32_t> calls;
  std::lock_guard<std::mutex> lock(mu);
  uint32_t n = ++calls[r12.u32];
  if (n <= 3 || (n % 25) == 0)
    REXLOG_INFO("[texture] caller {:08X}: args {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} (call {})", r12.u32, r3.u32,
                r4.u32, r5.u32, r6.u32, r7.u32, r8.u32, n);
}

// Texture loader entry points (sub_828F0100 / 828F0188 / 828F01E8 / 828F0260, all into sub_828EF8D0 which creates
// the D3D texture), right after "mflr r12": r12 = caller, r4 = source data / name.
static void UclTexLoadTrace(const char* which, uint32_t r4, uint32_t r12) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc)) return;
  static std::mutex mu;
  static std::map<uint32_t, uint32_t> calls;
  std::lock_guard<std::mutex> lock(mu);
  uint32_t n = ++calls[r12];
  if (n <= 3 || (n % 25) == 0) REXLOG_INFO("[texload] {} from {:08X}: r4 {:08X} (call {})", which, r12, r4, n);
}
void UclTexLoad0Hook(PPCRegister& r4, PPCRegister& r12) { UclTexLoadTrace("828F0100", r4.u32, r12.u32); }
void UclTexLoad1Hook(PPCRegister& r4, PPCRegister& r12) { UclTexLoadTrace("828F0188", r4.u32, r12.u32); }
void UclTexLoad2Hook(PPCRegister& r4, PPCRegister& r12) { UclTexLoadTrace("828F01E8", r4.u32, r12.u32); }
void UclTexLoad3Hook(PPCRegister& r4, PPCRegister& r12) { UclTexLoadTrace("828F0260", r4.u32, r12.u32); }

// Texture loader sub_828EF8D0 results (the cube-map DDS path fails, DDSRaster::CreateTexture retries every frame and
// the memory runs out): r3 after the surface load sub_828EDEE8 (0x828EFE10, 0x828EFF7C) and after the mip filter
// sub_828EF4A0 (0x828F0004). Negative = failure.
static void UclTexResult(const char* where, uint32_t r3) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc)) return;
  static std::mutex mu;
  static std::map<std::pair<std::string, uint32_t>, uint32_t> seen;
  std::lock_guard<std::mutex> lock(mu);
  uint32_t n = ++seen[{where, r3}];
  if (n <= 2 || (n % 50) == 0) REXLOG_INFO("[texresult] {} -> {:#010x} (x{})", where, r3, n);
}
void UclTexSurfResultHook(PPCRegister& r3) { UclTexResult("surface load (cube/2D)", r3.u32); }
void UclTexSurfResult2Hook(PPCRegister& r3) { UclTexResult("surface load (loop 2)", r3.u32); }
void UclTexMipResultHook(PPCRegister& r3) { UclTexResult("mip filter", r3.u32); }

// D3D resource release (sub_822EEA60) after the atomic decrement (0x822EEA94): r10 = new reference count,
// r31 = resource. And the game's raster release (sub_82289958, after "mr r31,r3" 0x82289968): r31 = resource
// (word 0 = D3D common flags, byte 0x34 = type).
void UclD3DReleaseHook(PPCRegister& r10, PPCRegister& r31) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc)) return;
  static std::atomic<uint32_t> total{0}, zero{0};
  uint32_t t = ++total;
  if (r10.u32 == 0) ++zero;
  if ((t % 200) == 0) REXLOG_INFO("[d3drelease] {} releases, {} reached 0", t, zero.load());
}
void UclRasterReleaseHook(PPCRegister& r31) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc)) return;
  auto* rt = rex::Runtime::instance();
  auto* memory = rt ? rt->memory() : nullptr;
  if (!memory) return;
  const uint8_t* p = memory->TranslateVirtual<const uint8_t*>(r31.u32);
  uint32_t w0 = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  uint32_t refs = (uint32_t(p[4]) << 24) | (uint32_t(p[5]) << 16) | (uint32_t(p[6]) << 8) | p[7];
  static std::atomic<uint32_t> n{0};
  uint32_t c = ++n;
  if (c <= 5 || (c % 100) == 0)
    REXLOG_INFO("[rasterrelease] #{} res {:08X} word0 {:08X} refs {} type byte {:02X}", c, r31.u32, w0, refs, p[0x34]);
}

// D3D resource destroy (sub_822EE4C0, after "mr r31,r3" at 0x822EE4D4): word 0 of the resource (type in the low
// nibble, 0x40000000 = memory not owned -> not freed). And the game's XMemFree (sub_821A7F10 after "mr r31,r3",
// 0x821A7F24): r3 = address, r4 = attributes.
void UclD3DDestroyHook(PPCRegister& r31) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc)) return;
  auto* rt = rex::Runtime::instance();
  auto* memory = rt ? rt->memory() : nullptr;
  if (!memory) return;
  const uint8_t* p = memory->TranslateVirtual<const uint8_t*>(r31.u32);
  uint32_t w0 = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  static std::mutex mu;
  static std::map<uint32_t, uint32_t> kinds;  // (type | notowned<<8 | bit31<<9) -> count
  std::lock_guard<std::mutex> lock(mu);
  uint32_t key = (w0 & 0xF) | ((w0 >> 30 & 1) << 8) | ((w0 >> 31) << 9);
  uint32_t n = ++kinds[key];
  if (n <= 2 || (n % 100) == 0)
    REXLOG_INFO("[d3ddestroy] type {} notowned {} bit31 {}: {} so far (word0 {:08X})", key & 0xF, (key >> 8) & 1,
                key >> 9, n, w0);
}
void UclXMemFreeHook(PPCRegister& r3, PPCRegister& r4) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc) || !(r4.u32 & 0x80000000u)) return;
  static std::atomic<uint32_t> n{0};
  uint32_t c = ++n;
  if (c <= 3 || (c % 100) == 0)
    REXLOG_INFO("[xmemfree] physical free #{} addr {:08X} attr {:08X}", c, r3.u32, r4.u32);
}

// DDSRaster event handlers: create (sub_825639E8, after "mr r31,r3" at 0x825639F8) and destroy (sub_82563B98,
// 0x82563BB0). r31 = raster object; +0x0C = resource holder (its +4 = cached texture), +0x3C = texture, r12 = caller.
static uint32_t GuestU32(uint32_t va) {
  auto* rt = rex::Runtime::instance();
  auto* memory = rt ? rt->memory() : nullptr;
  if (!memory || !va) return 0;
  // Only committed, readable pages (the stack walk ran off the top of a stack: access violation, 13 Dec).
  auto* heap = memory->LookupHeap(va);
  uint32_t access = 0;
  if (!heap || !heap->QueryProtect(va & ~3u, &access) || !access) return 0;
  const uint8_t* p = memory->TranslateVirtual<const uint8_t*>(va);
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
// Guest call stack from the back chain (0(r1) = caller's frame; the caller's LR was saved at its frame - 8, the
// "stw r12,-8(r1)" of every prologue). Up to 12 frames.
static std::string GuestBacktrace(uint32_t r1) {
  std::string out;
  uint32_t sp = r1;
  for (int i = 0; i < 12 && sp >= 0x70000000u && sp < 0x80000000u; ++i) {
    uint32_t prev = GuestU32(sp);
    if (prev <= sp || prev >= 0x80000000u) break;
    char buf[16];
    snprintf(buf, sizeof(buf), " %08X", GuestU32(prev - 8));
    out += buf;
    sp = prev;
  }
  return out;
}
void UclRasterCreateHook(PPCRegister& r31, PPCRegister& r12, PPCRegister& r1) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc)) return;
  static std::mutex mu;
  static std::map<uint32_t, uint32_t> per_obj;
  std::lock_guard<std::mutex> lock(mu);
  uint32_t n = ++per_obj[r31.u32];
  uint32_t holder = GuestU32(r31.u32 + 0x0C);
  if (n <= 3 || (n % 50) == 0)
    REXLOG_INFO("[rastercreate] obj {:08X} call {} from {:08X}: holder {:08X} cached {:08X} tex {:08X} objs {}",
                r31.u32, n, r12.u32, holder, holder ? GuestU32(holder + 4) : 0, GuestU32(r31.u32 + 0x3C),
                per_obj.size());
  if (per_obj.size() <= 4 || (per_obj.size() % 100) == 0)
    REXLOG_INFO("[rastercreate] stack:{}", GuestBacktrace(r1.u32));
}
void UclRasterDestroyHook(PPCRegister& r31, PPCRegister& r12) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc)) return;
  static std::atomic<uint32_t> n{0};
  uint32_t c = ++n;
  if (c <= 5 || (c % 50) == 0)
    REXLOG_INFO("[rasterdestroy] #{} obj {:08X} from {:08X} tex {:08X}", c, r31.u32, r12.u32, GuestU32(r31.u32 + 0x3C));
}

// AssetManager::FileLoadRequest (sub_823EA090, after "mr r27,r4" at 0x823EA0B0): r27 = file name, r12 = caller.
// Counts requests per file: the match load seems to ask for the same assets again and again.
static std::string GuestCString(uint32_t va) {
  std::string out;
  for (int i = 0; i < 160; ++i) {
    uint32_t w = GuestU32((va + i) & ~3u);
    char c = char((w >> (24 - 8 * ((va + i) & 3))) & 0xFF);
    if (!c) break;
    out += (c >= 32 && c < 127) ? c : '.';
  }
  return out;
}
void UclFileLoadRequestHook(PPCRegister& r27, PPCRegister& r12) {
  if (!REXCVAR_GET(uefa0607_trace_physalloc)) return;
  static std::mutex mu;
  static std::map<std::string, uint32_t> per_file;
  std::string name = GuestCString(r27.u32);
  std::lock_guard<std::mutex> lock(mu);
  uint32_t n = ++per_file[name];
  if (n <= 2 || (n % 20) == 0)
    REXLOG_INFO("[fileload] {} (request {}) from {:08X}, {} files so far", name, n, r12.u32, per_file.size());
}

// ---- [antlog] EA::Ant debug prints and the HumanIK rig characterization result (13 Dec 22:50, pose hunt) --------
// sub_823C9438 is EA::Ant's printf (to a logger that the retail game never sets, so nothing is printed); sub_823C8148
// characterizes a rig for HumanIK (sub_823C79D8 returns 0 = "Failed to characterize the rig ... T-pose ...").
REXCVAR_DEFINE_BOOL(uefa0607_ant_log, false, "Game", "Diagnostics: log EA::Ant's debug prints and HumanIK rig setup");
void UclAntPrintHook(PPCRegister& r3, PPCRegister& r4) {
  if (!REXCVAR_GET(uefa0607_ant_log)) return;
  static std::atomic<int> n{0};
  if (n.fetch_add(1) > 400) return;
  const std::string fmt = GuestCString(r3.u32);
  std::string arg;
  if (fmt.find("%s") != std::string::npos && r4.u32 >= 0x10000) arg = GuestCString(r4.u32);
  REXLOG_INFO("[antlog] {} | {} | r4 {:08X}", fmt, arg, r4.u32);
}
void UclHikCharacterizeHook(PPCRegister& r3) {
  if (!REXCVAR_GET(uefa0607_ant_log)) return;
  static std::atomic<int> n{0};
  if (n.fetch_add(1) > 100) return;
  REXLOG_INFO("[antlog] HumanIK characterize -> {}", r3.u32 & 0xFF);
}

// [hikoff] A/B (13 Dec 22:55): skip the HumanIK solve (sub_823C6C38: sets the effectors, then solves) to see whether
// the players' upper-body poses come from it. --uefa0607_hik_off.
REXCVAR_DEFINE_BOOL(uefa0607_hik_off, false, "Game", "A/B: skip the HumanIK solve (diagnostics)");
bool UclHikSkipHook(PPCRegister& r3) {
  (void)r3;
  return REXCVAR_GET(uefa0607_hik_off);
}

// [runstyleoff] A/B (13 Dec 23:30): skip EA::Ant HIkRunStyle's evaluation (sub_8266B950: arm swing offset / scale /
// elbow and posture offset, by run speed) to see whether it bends the standing players. --uefa0607_runstyle_off.
REXCVAR_DEFINE_BOOL(uefa0607_runstyle_off, false, "Game", "A/B: skip the HumanIK run style node (diagnostics)");
bool UclRunStyleSkipHook(PPCRegister& r3) {
  (void)r3;
  return REXCVAR_GET(uefa0607_runstyle_off);
}

// ---- [assetpace] AssetManager worker pace (A/B, 13 Dec 21:45) ------------------------------------------------------
// The worker loop (sub_823EA708, loop head 0x823EA738) finishes each charactercmn load before the next character asks
// for it (fast PC file reads), so every character gets its own cached file, which is let go when the load is done
// ([texshare] above). On the console the requests overlapped (slow disc) and all characters shared one. Data inside
// the released file (skeletons / rigs?) may then be read after it is freed: players' arms and torsos in odd poses.
// With uefa0607_asset_pace_ms > 0 the worker waits that long per pass, so a burst of requests finds the file still
// loading and shares it, as on the console.
REXCVAR_DEFINE_INT32(uefa0607_asset_pace_ms, 0, "Game",
                     "AssetManager worker: milliseconds to wait per pass (0 = off; A/B for shared character files)");
void UclAssetWorkerPaceHook(PPCRegister& r26) {
  (void)r26;
  const int ms = REXCVAR_GET(uefa0607_asset_pace_ms);
  if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// ---- [texshare] DDS textures shared by content -----------------------------------------------------------------
// The match load asks for data\sceneassets\charactercmn\charactercmn_6.rx2 + envd_6 / envs_6 / env_6.dds once per
// character on the pitch (80+). On the console the requests overlap (slow disc) and all characters share one
// AssetManager cached file, so DDSRaster::CreateTexture (sub_825639E8) finds the texture in the holder (+4) and only
// adds a reference. Here every load finishes before the next request: the cached file is gone each time, every
// character makes its own three 128x128 cube maps (2 x 0x30000 bytes each) and physical memory runs out on the
// loading screen (13 Dec 2026). Fix: before the loader call of each branch (0x82563A84 / 0x82563AC4 / 0x82563B04:
// r4 = DDS data, r5 = size, r6 = output slot) look the content up; a texture made from the same bytes before is
// reused (reference + 1, r3 = 0, jump to 0x82563B08 where the game stores it). After a real load (0x82563B08,
// r3 = 0, r29 = slot) the new texture is remembered with one reference of our own, so it stays valid.
REXCVAR_DEFINE_BOOL(uefa0607_share_dds_textures, true, "Game",
                    "Share DDS textures made from the same file between characters (the console did; without it "
                    "the first match ran out of memory while loading)");

static uint8_t* GuestPtr(uint32_t va) {
  auto* rt = rex::Runtime::instance();
  auto* memory = rt ? rt->memory() : nullptr;
  return memory ? memory->TranslateVirtual<uint8_t*>(va) : nullptr;
}
static uint64_t ContentKey(uint32_t data, uint32_t size) {
  const uint8_t* p = GuestPtr(data);
  if (!p || !size || size > 0x4000000u) return 0;
  uint64_t h = 0xcbf29ce484222325ull ^ size;
  for (uint32_t i = 0; i < size; ++i) h = (h ^ p[i]) * 0x100000001b3ull;  // FNV-1a over the whole file
  return h ? h : 1;
}
static void GuestAddRef(uint32_t res) {
  uint8_t* p = GuestPtr(res + 4);
  if (!p) return;
  uint32_t v = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  ++v;
  p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
}
static std::mutex g_texshare_mu;
static std::map<uint64_t, uint32_t> g_texshare;  // content key -> texture
static thread_local uint64_t t_texshare_key = 0;

bool UclTexSharePreHook(PPCRegister& r3, PPCRegister& r4, PPCRegister& r5, PPCRegister& r6) {
  t_texshare_key = 0;
  if (!REXCVAR_GET(uefa0607_share_dds_textures)) return false;
  const uint64_t key = ContentKey(r4.u32, r5.u32);
  if (!key) return false;
  std::lock_guard<std::mutex> lock(g_texshare_mu);
  auto it = g_texshare.find(key);
  if (it == g_texshare.end()) {
    t_texshare_key = key;  // remember for the post hook
    return false;
  }
  uint8_t* out = GuestPtr(r6.u32);
  if (!out) return false;
  GuestAddRef(it->second);
  out[0] = uint8_t(it->second >> 24); out[1] = uint8_t(it->second >> 16);
  out[2] = uint8_t(it->second >> 8); out[3] = uint8_t(it->second);
  r3.u64 = 0;
  static std::atomic<uint32_t> reused{0};
  uint32_t n = ++reused;
  if (n <= 3 || (n % 50) == 0)
    REXLOG_INFO("[texshare] reused texture {:08X} ({} bytes of DDS, {} reuses so far)", it->second, r5.u32, n);
  return true;
}
void UclTexSharePostHook(PPCRegister& r3, PPCRegister& r29) {
  const uint64_t key = t_texshare_key;
  t_texshare_key = 0;
  if (!key || r3.u32 != 0) return;
  const uint32_t tex = GuestU32(r29.u32);
  if (!tex) return;
  std::lock_guard<std::mutex> lock(g_texshare_mu);
  if (g_texshare.emplace(key, tex).second) {
    GuestAddRef(tex);  // our own reference: the shared texture outlives the first character
    REXLOG_INFO("[texshare] new shared texture {:08X} ({} kept)", tex, g_texshare.size());
  }
}

// [cut60] Cutscenes / replays / walk-out at the normal frame rate (config/uefa0607_overrides.toml): the game asks for
// present interval 2 (30 fps) in presentation scenes; r30 is kept at 1. Its simulation is time-based (60 Hz step).
REXCVAR_DEFINE_BOOL(uefa0607_60fps_cutscenes, true, "Game",
                    "Cutscenes, replays and the walk-out at the normal frame rate instead of 30 fps");
void UclCutscenePresentHook(PPCRegister& r30) {
  if (!REXCVAR_GET(uefa0607_60fps_cutscenes))
    return;
  static std::atomic<bool> logged{false};
  if (r30.u32 == 2 && !logged.exchange(true))
    REXLOG_INFO("[fps] cutscene asked for present interval 2; keeping 1");
  r30.u64 = 1;
}

// ---- [hikeff] HumanIK effector requests (14 Dec, pose hunt) -------------------------------------------------------
// Players run with their forearms raised and hands pulled in front of the chest (keepers: hands at the face). This
// looks like HumanIK hand effectors pulling with full reach. sub_823C6C38 copies an effector request (r31: +64 index,
// +68 / +72 / +80 compared with the HIK state's values at +2816 / +2820 / +2828 + 16 * index) into the HIK character
// state (r30+40). --uefa0607_hik_log logs the requests; --uefa0607_hik_zero_reach zeroes them before use (A/B).
REXCVAR_DEFINE_BOOL(uefa0607_hik_log, false, "Game", "Diagnostics: log HumanIK effector requests");
REXCVAR_DEFINE_BOOL(uefa0607_hik_zero_reach, false, "Game", "A/B: zero every HumanIK effector request (diagnostics)");
static float GuestF32(uint32_t va) {
  uint32_t u = GuestU32(va);
  float f;
  memcpy(&f, &u, 4);
  return f;
}
void UclHikEffectorHook(PPCRegister& r30, PPCRegister& r31) {
  const bool log = REXCVAR_GET(uefa0607_hik_log), zero = REXCVAR_GET(uefa0607_hik_zero_reach);
  if (!log && !zero) return;
  const uint32_t req = r31.u32;
  const uint32_t idx = GuestU32(req + 64);
  if (log) {
    static std::mutex mu;
    static std::map<uint32_t, uint32_t> seen;  // index -> count
    std::lock_guard<std::mutex> lock(mu);
    uint32_t n = ++seen[idx];
    if (n <= 3 || (n % 2000) == 0) {
      const uint32_t st = GuestU32(r30.u32 + 40);
      const uint32_t e = st + 2816 + 16 * idx;
      REXLOG_INFO("[hikeff] eff {} (x{}) req {:08X}: {:.3f} {:.3f} {:.3f} {:.3f} | state {:.3f} {:.3f} {:.3f} {:.3f} | "
                  "pos {:.1f} {:.1f} {:.1f}",
                  idx, n, req, GuestF32(req + 68), GuestF32(req + 72), GuestF32(req + 76), GuestF32(req + 80),
                  GuestF32(e), GuestF32(e + 4), GuestF32(e + 8), GuestF32(e + 12), GuestF32(req), GuestF32(req + 4),
                  GuestF32(req + 8));
    }
  }
  if (zero) {
    uint8_t* p = GuestPtr(req + 68);
    if (p) memset(p, 0, 16);
  }
}

// [hikstance] HumanIK characterization input (14 Dec): the stance pose (should be a T-pose) node by node.
void UclHikStanceHook(PPCRegister& r4, PPCRegister& r5) {
  if (!REXCVAR_GET(uefa0607_hik_log)) return;
  static std::atomic<int> n{0};
  if (n.fetch_add(1) > 160) return;
  const uint32_t m = r5.u32;
  REXLOG_INFO("[hikstance] node {:2d}: [{:.3f} {:.3f} {:.3f} {:.3f}] [{:.3f} {:.3f} {:.3f} {:.3f}] [{:.3f} {:.3f} {:.3f} "
              "{:.3f}] [{:.2f} {:.2f} {:.2f} {:.3f}]",
              int32_t(r4.u32), GuestF32(m), GuestF32(m + 4), GuestF32(m + 8), GuestF32(m + 12), GuestF32(m + 16),
              GuestF32(m + 20), GuestF32(m + 24), GuestF32(m + 28), GuestF32(m + 32), GuestF32(m + 36),
              GuestF32(m + 40), GuestF32(m + 44), GuestF32(m + 48), GuestF32(m + 52), GuestF32(m + 56),
              GuestF32(m + 60));
}
void UclHikCharResultHook(PPCRegister& r3) {
  if (!REXCVAR_GET(uefa0607_hik_log)) return;
  static std::atomic<int> n{0};
  if (n.fetch_add(1) < 40) REXLOG_INFO("[hikstance] characterize result {}", r3.u32 & 0xFF);
}

// [hikfk] The FK (animation) pose HumanIK gets each frame, for the first character seen: hips, spine, left arm chain,
// head; every 30th frame of that character, 10 times.
void UclHikFkHook(PPCRegister& r4, PPCRegister& r5, PPCRegister& r27) {
  if (!REXCVAR_GET(uefa0607_hik_log)) return;
  static std::atomic<uint32_t> owner{0};
  static std::atomic<int> frames{0};
  uint32_t expected = 0;
  owner.compare_exchange_strong(expected, r27.u32);
  if (owner.load() != r27.u32) return;
  const int node = int32_t(r4.u32);
  if (node == 1) frames.fetch_add(1);
  const int f = frames.load();
  if (f > 300 || (f % 30) != 1) return;
  if (node != 1 && node != 8 && node != 9 && node != 10 && node != 11 && node != 15 && node != 2 && node != 3) return;
  const uint32_t m = r5.u32;
  REXLOG_INFO("[hikfk] f{} node {:2d}: [{:.3f} {:.3f} {:.3f}] [{:.3f} {:.3f} {:.3f}] [{:.3f} {:.3f} {:.3f}] "
              "t [{:.2f} {:.2f} {:.2f} {:.2f}]",
              f, node, GuestF32(m), GuestF32(m + 4), GuestF32(m + 8), GuestF32(m + 16), GuestF32(m + 20),
              GuestF32(m + 24), GuestF32(m + 32), GuestF32(m + 36), GuestF32(m + 40), GuestF32(m + 48),
              GuestF32(m + 52), GuestF32(m + 56), GuestF32(m + 60));
}

// [hikout] HumanIK's output per node for the first character seen (as [hikfk]).
static thread_local uint32_t t_hikout_node = 0xFFFFFFFFu, t_hikout_mat = 0;
void UclHikOutPreHook(PPCRegister& r4, PPCRegister& r5, PPCRegister& r19) {
  (void)r19;
  if (!REXCVAR_GET(uefa0607_hik_log)) return;
  t_hikout_node = r4.u32;
  t_hikout_mat = r5.u32;
}
void UclHikOutPostHook(PPCRegister& r19) {
  if (!REXCVAR_GET(uefa0607_hik_log)) return;
  const uint32_t node = t_hikout_node, m = t_hikout_mat;
  t_hikout_node = 0xFFFFFFFFu;
  if (node == 0xFFFFFFFFu || !m) return;
  static std::atomic<uint32_t> owner{0};
  static std::atomic<int> frames{0};
  uint32_t expected = 0;
  owner.compare_exchange_strong(expected, r19.u32);
  if (owner.load() != r19.u32) return;
  if (node == 1) frames.fetch_add(1);
  const int f = frames.load();
  if (f > 300 || (f % 30) != 1) return;
  if (node != 1 && node != 8 && node != 9 && node != 10 && node != 11 && node != 15 && node != 2 && node != 3) return;
  REXLOG_INFO("[hikout] f{} node {:2d}: [{:.3f} {:.3f} {:.3f}] [{:.3f} {:.3f} {:.3f}] [{:.3f} {:.3f} {:.3f}] "
              "t [{:.2f} {:.2f} {:.2f} {:.2f}]",
              f, node, GuestF32(m), GuestF32(m + 4), GuestF32(m + 8), GuestF32(m + 16), GuestF32(m + 20),
              GuestF32(m + 24), GuestF32(m + 32), GuestF32(m + 36), GuestF32(m + 40), GuestF32(m + 48),
              GuestF32(m + 52), GuestF32(m + 56), GuestF32(m + 60));
}

// ---- [palwatch] Who writes the bone texture (14 Dec, pose hunt) -----------------------------------------------------
// The skeleton after HumanIK is natural (posedump) but the bone texture is not, so the fault is in the code that builds
// the skin matrices. --uefa0607_palette_watch=0xB785A000: once the pose dump fires, the host pages of that guest range
// (512 KB, every physical view) become read-only; the first write logs the host RIP's guest function (nearest
// PPCFuncMappings entry) and the guest back chain, then the pages are made writable again.
#include <windows.h>
#include <rex/ppc/func.h>
#include <rex/system/thread_state.h>
#include <algorithm>
#include <vector>
extern PPCFuncMapping PPCFuncMappings[];
REXCVAR_DEFINE_STRING(uefa0607_palette_watch, "", "Game", "Diagnostics: guest address of the bone texture to watch");
static std::vector<std::pair<uintptr_t, uint32_t>> g_hostToGuest;
static uint8_t* g_watchHost[3] = {};
static size_t kWatchSize = 0x101000;
static std::atomic<int> g_watchHits{0};
static uint32_t GuestOfHost(uintptr_t rip) {
  auto it = std::upper_bound(g_hostToGuest.begin(), g_hostToGuest.end(), std::make_pair(rip, UINT32_MAX));
  return it == g_hostToGuest.begin() ? 0 : std::prev(it)->second;
}
static void WatchProtect(DWORD prot) {
  for (uint8_t* h : g_watchHost) {
    DWORD old;
    if (h) VirtualProtect(h, kWatchSize, prot, &old);
  }
}
static uint32_t g_watchLo = 0, g_watchHi = 0;  // exact guest range to report ("ADDR,SIZE" form)
static uint8_t* g_watchExactHost = nullptr;
static thread_local bool t_rearm = false;
static LONG CALLBACK PaletteWatchVeh(PEXCEPTION_POINTERS e) {
  const DWORD code = e->ExceptionRecord->ExceptionCode;
  if (code == EXCEPTION_SINGLE_STEP && t_rearm) {
    t_rearm = false;
    if (g_watchHits.load() < 8) WatchProtect(PAGE_READONLY);
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  if (code != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
  const uintptr_t a = e->ExceptionRecord->ExceptionInformation[1];
  bool ours = false;
  for (uint8_t* h : g_watchHost)
    if (h && a >= uintptr_t(h) && a < uintptr_t(h) + kWatchSize) ours = true;
  if (!ours) return EXCEPTION_CONTINUE_SEARCH;
  WatchProtect(PAGE_READWRITE);
  const bool exact = !g_watchExactHost || (a >= uintptr_t(g_watchExactHost) &&
                                           a < uintptr_t(g_watchExactHost) + (g_watchHi - g_watchLo));
  if (!exact) {  // a neighbour in the same page: let this one instruction through, then protect again
    t_rearm = true;
    e->ContextRecord->EFlags |= 0x100;
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  const uintptr_t rip = e->ContextRecord->Rip;
  if (g_watchExactHost && GuestOfHost(rip) == 0x823A6310u) {  // memcpy: not interesting, keep watching
    t_rearm = true;
    e->ContextRecord->EFlags |= 0x100;
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  std::string chain;
  uint32_t lr = 0;
  if (auto* ts = rex::runtime::ThreadState::Get()) {
    PPCContext* ctx = ts->context();
    lr = uint32_t(ctx->lr);
    chain = GuestBacktrace(ctx->r1.u32);
  }
  const int hit = g_watchHits.fetch_add(1);
  if (hit < 8) {
    REXLOG_INFO("[palwatch] write at host {:X} by guest fn {:08X} (rip {:X}), lr {:08X}, stack:{}", a,
                GuestOfHost(rip), rip, lr, chain);
    if (g_watchExactHost && hit < 7) {  // keep watching (each hit once per instruction)
      t_rearm = true;
      e->ContextRecord->EFlags |= 0x100;
    }
  }
  return EXCEPTION_CONTINUE_EXECUTION;
}
static void PaletteWatchArm() {
  const std::string v = REXCVAR_GET(uefa0607_palette_watch);
  if (v.empty()) return;
  char* end = nullptr;
  const uint32_t va = uint32_t(strtoul(v.c_str(), &end, 0));
  const bool single = end && *end == ',';  // "ADDR,SIZE": that range only, one view
  if (single) kWatchSize = size_t(strtoul(end + 1, nullptr, 0));
  if (g_hostToGuest.empty()) {
    for (PPCFuncMapping* m = PPCFuncMappings; m->guest; ++m)
      g_hostToGuest.emplace_back(reinterpret_cast<uintptr_t>(m->host), uint32_t(m->guest));
    std::sort(g_hostToGuest.begin(), g_hostToGuest.end());
    AddVectoredExceptionHandler(1, PaletteWatchVeh);
  }
  const uint32_t low = va & 0x1FFFFFFFu;
  const uint32_t views[3] = {0xA0000000u | low, 0xC0000000u | low, 0xE0000000u | low};
  auto* rt = rex::Runtime::instance();
  uint8_t* vbase = rt && rt->memory() ? rt->memory()->virtual_membase() : nullptr;
  if (!vbase) return;
  for (int i = 0; i < 3; ++i) g_watchHost[i] = vbase + views[i] + (views[i] >= 0xE0000000u ? 0x1000u : 0u);
  if (single) {
    g_watchHost[0] = vbase + (va & ~0xFFFu) + (va >= 0xE0000000u ? 0x1000u : 0u);
    g_watchHost[1] = g_watchHost[2] = nullptr;
    g_watchLo = va;
    g_watchHi = va + uint32_t(kWatchSize);
    g_watchExactHost = vbase + va + (va >= 0xE0000000u ? 0x1000u : 0u);
    kWatchSize = ((va & 0xFFFu) + kWatchSize + 0xFFFu) & ~size_t(0xFFF);
  }
  WatchProtect(PAGE_READONLY);
  REXLOG_INFO("[palwatch] armed {:08X} ({} functions mapped)", va, g_hostToGuest.size());
}

// [posedump] One frame of one character's skeleton after HumanIK (global matrices + parent table), written to
// posedump.bin in the working folder: u32 count, then count x u16 parents, then count x 16 floats (big-endian).
void UclPoseDumpHook(PPCRegister& r18, PPCRegister& r19, PPCRegister& r29) {
  if (!REXCVAR_GET(uefa0607_hik_log)) return;
  static std::mutex mu;
  static std::map<uint32_t, int> calls;  // owner -> calls
  int c, ownerIndex;
  {
    std::lock_guard<std::mutex> lock(mu);
    auto it = calls.find(r19.u32);
    if (it == calls.end()) {
      if (calls.size() >= 6) return;
      it = calls.emplace(r19.u32, 0).first;
    }
    c = it->second++;
    ownerIndex = int(std::distance(calls.begin(), it));
  }
  if (c == 400) PaletteWatchArm();
  if (c != 400) return;
  const uint32_t count = GuestU32(r18.u32 + 4) >> 16;
  const uint32_t parents = GuestU32(r18.u32 + 8);
  const uint8_t* par = GuestPtr(parents);
  const uint8_t* mats = GuestPtr(r29.u32);
  if (!par || !mats || count == 0 || count > 1024) return;
  char name[64];
  snprintf(name, sizeof(name), "posedump_%08X.bin", r19.u32);
  if (FILE* f = fopen(name, "wb")) {
    fwrite(&count, 4, 1, f);
    fwrite(par, 2, count, f);
    fwrite(mats, 64, count, f);
    fclose(f);
  }
  REXLOG_INFO("[posedump] {} bones written to {} (owner #{}, skeleton {:08X}, pose {:08X})", count, name, ownerIndex,
              r18.u32, r29.u32);
}

// [paldump] A (per mesh bone, 64 bytes) and B (64 bytes) of the bone texture builder for 6 objects, once.
void UclPalDumpHook(PPCRegister& r3, PPCRegister& r8, PPCRegister& r9, PPCRegister& r11, PPCRegister& r30) {
  if (!REXCVAR_GET(uefa0607_hik_log) || r9.u32 != 0) return;
  static std::atomic<int> calls{0};
  const int c = calls.fetch_add(1);
  if (c < 6000 || c >= 6006) return;
  const uint32_t count = r8.u32;
  if (!count || count > 512) return;
  const uint8_t* a = GuestPtr(r11.u32);
  const uint8_t* b = GuestPtr(r3.u32);
  if (!a || !b) return;
  char name[64];
  snprintf(name, sizeof(name), "paldump_%d.bin", c - 6000);
  if (FILE* f = fopen(name, "wb")) {
    fwrite(&count, 4, 1, f);
    fwrite(a, 64, count, f);
    fwrite(b, 64, count, f);
    fclose(f);
  }
  REXLOG_INFO("[paldump] {} bones, A {:08X} B {:08X} object {:08X} -> {}", count, r11.u32, r3.u32, r30.u32, name);
}

// [encdump] (14 Dec, pose hunt) entry of sub_826D37D0, the pose stream encoder whose output sub_826D4930 decodes into
// the render matrices: r3 = object (+32 -> +0 bone count), r5 = the input matrices (64 bytes a bone). Dumps the input
// of the first objects at their 400th call to encdump_<object>.bin: u32 count, count x 64 bytes (big-endian).
void UclEncDumpHook(PPCRegister& r3, PPCRegister& r4, PPCRegister& r5) {
  (void)r4;
  if (!REXCVAR_GET(uefa0607_hik_log)) return;
  static std::mutex mu;
  static std::map<uint32_t, int> calls;
  int c;
  {
    std::lock_guard<std::mutex> lock(mu);
    auto it = calls.find(r3.u32);
    if (it == calls.end()) {
      if (calls.size() >= 6) return;
      it = calls.emplace(r3.u32, 0).first;
    }
    c = it->second++;
  }
  if (c != 400) return;
  { extern void UclEncArm(uint32_t); UclEncArm(r3.u32); }
  const uint32_t count = GuestU32(GuestU32(r3.u32 + 32));
  const uint8_t* mats = GuestPtr(r5.u32);
  if (!mats || count == 0 || count > 1024) return;
  char name[64];
  snprintf(name, sizeof(name), "encdump_%08X.bin", r3.u32);
  if (FILE* f = fopen(name, "wb")) {
    fwrite(&count, 4, 1, f);
    fwrite(mats, 64, count, f);
    fclose(f);
  }
  REXLOG_INFO("[encdump] {} bones from {:08X} written to {} (stream obj {:08X})", count, r5.u32, name, r4.u32);
}

// [encq] (14 Dec, pose hunt) inside the encoder, per bone: the local matrix (world x inverse parent, 96(r1) after
// sub_826CCBE0), and the matrix and quaternion around the matrix->quaternion call sub_8265EE78 (1056(r1) = quat).
// Armed by [encdump] for one call; written to encq.bin: u32 count, then per bone 64 local + 64 matrix + 16 quat.
static std::atomic<uint32_t> g_encArmed{0};
static std::vector<uint8_t> g_encRec;
static std::atomic<bool> g_encDone{false};
void UclEncArm(uint32_t obj) {
  uint32_t z = 0;
  if (g_encDone.load()) return;
  if (g_encArmed.compare_exchange_strong(z, obj)) g_encRec.assign(256 * 144, 0);
}
static thread_local bool t_encMine = false;
void UclEncLocalHook(PPCRegister& r1, PPCRegister& r27, PPCRegister& r29) {
  (void)r27;
  if (!g_encArmed.load() || g_encDone.load()) return;
  t_encMine = true;
  const uint32_t i = r29.u32;
  if (i < 256) if (const uint8_t* m = GuestPtr(r1.u32 + 96)) memcpy(&g_encRec[i * 144], m, 64);
}
void UclEncQuatHook(PPCRegister& r1, PPCRegister& r29) {
  if (!t_encMine || g_encDone.load()) return;
  const uint32_t i = r29.u32;
  if (i >= 256) return;
  if (const uint8_t* m = GuestPtr(r1.u32 + 96)) memcpy(&g_encRec[i * 144 + 64], m, 64);
  if (const uint8_t* q = GuestPtr(r1.u32 + 1056)) memcpy(&g_encRec[i * 144 + 128], q, 16);
}
void UclEncEndHook(PPCRegister& r29) {
  if (!t_encMine || g_encDone.exchange(true)) return;
  const uint32_t count = std::min<uint32_t>(r29.u32, 256);
  if (FILE* f = fopen("encq.bin", "wb")) {
    fwrite(&count, 4, 1, f);
    fwrite(g_encRec.data(), 144, count, f);
    fclose(f);
  }
  REXLOG_INFO("[encq] {} bones written to encq.bin", count);
}
void UclEncPath2Hook(PPCRegister& r29) {
  static std::atomic<int> n{0};
  if (REXCVAR_GET(uefa0607_hik_log) && n.fetch_add(1) < 3) REXLOG_INFO("[encq] second encoder path used (bone {})", r29.u32);
}

// [decq] (14 Dec, pose hunt) in the pose stream decoder sub_826D4930 after it builds a bone's matrix (0x826D5314):
// 448(r1) = normalized quaternion, 288(r1) = scale, 208(r1) = translation, r11 = the 64-byte output matrix.
// One decoder call (the 3000th) is written to decq.bin: per bone 16 quat + 16 scale + 16 trans + 64 matrix.
static std::atomic<int> g_decCall{0};
static thread_local bool t_decMine = false;
static thread_local std::vector<uint8_t> g_decRec;
static std::atomic<bool> g_decDone{false};
void UclDecStartHook(PPCRegister& r3) {
  (void)r3;
  if (!REXCVAR_GET(uefa0607_hik_log) || g_decDone.load() || !g_encDone.load()) return;
  t_decMine = g_decCall.fetch_add(1) < 60;  // the next 60 decoder calls after [encq]
  if (t_decMine) g_decRec.clear();
}
void UclDecBoneHook(PPCRegister& r1, PPCRegister& r11) {
  if (!t_decMine || g_decDone.load()) return;
  const uint8_t* q = GuestPtr(r1.u32 + 448);
  const uint8_t* sc = GuestPtr(r1.u32 + 288);
  const uint8_t* t = GuestPtr(r1.u32 + 208);
  const uint8_t* m = GuestPtr(r11.u32);
  if (!q || !sc || !t || !m) return;
  g_decRec.insert(g_decRec.end(), q, q + 16);
  g_decRec.insert(g_decRec.end(), sc, sc + 16);
  g_decRec.insert(g_decRec.end(), t, t + 16);
  g_decRec.insert(g_decRec.end(), m, m + 64);
}
void UclDecEndHook(PPCRegister& r30) {
  (void)r30;
  if (!t_decMine) return;
  t_decMine = false;
  static std::mutex mu;
  std::lock_guard<std::mutex> lock(mu);
  if (FILE* f = fopen("decq.bin", "ab")) {
    const uint32_t n = uint32_t(g_decRec.size() / 112);
    fwrite(&n, 4, 1, f);
    fwrite(g_decRec.data(), 1, g_decRec.size(), f);
    fclose(f);
  }
}

// ---- [recvtick] [idlerate] CommUDP match link (14 Dec, from Euro 2008; see the toml) -----------------------------
// CommUDP stores the packet's receive tick (sin_zero, 0 in our sockets) as its last-receive time: use now instead.
void UclCommUdpRecvTickHook(PPCRegister& r11, PPCRegister& r27) { r11.u64 = r27.u32; }
// CommUDP's socket callback idle period: 100 ms in the game, 5 ms here.
REXCVAR_DEFINE_INT32(uefa0607_commudp_idle_ms, 5, "Game", "CommUDP socket callback idle period in ms (game: 100)");
void UclCommUdpIdleRateHook(PPCRegister& r5) {
  int ms = REXCVAR_GET(uefa0607_commudp_idle_ms);
  if (ms <= 0 || ms > 1000) ms = 5;
  REXLOG_INFO("[idlerate] CommUDP idle period {} ms -> {} ms", r5.u32, ms);
  r5.u64 = uint32_t(ms);
}

// [netlog] (14 Dec, goal net hunt) sub_8253E178 (goal net render: netting "animatenet" + ropes "animaterope") at
// 0x8253E234: r29 = netting technique passes, r31 = net object (+4112 node count, +4176 goal index, +4180 primitive).
void UclNetHook(PPCRegister& r29, PPCRegister& r31) {
  if (!REXCVAR_GET(uefa0607_hik_log)) return;
  static std::atomic<int> n{0};
  if (n.fetch_add(1) >= 12) return;
  REXLOG_INFO("[netlog] net {:08X}: passes {} nodes {} goal {} prim {} 4108 {:08X} 4136 {:08X} 4148g {}", r31.u32, r29.u32,
              GuestU32(r31.u32 + 4112), GuestU32(r31.u32 + 4176), GuestU32(r31.u32 + 4180), GuestU32(r31.u32 + 4108),
              GuestU32(r31.u32 + 4136), GuestU32(0x82D11034));
}

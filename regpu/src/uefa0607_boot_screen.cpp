// [uclboot] UCL 06-07 (17 Dec 2026): the first-start screens from the player's own intro movie (NEW_PORT.md section 5).
// - Host::bootScreen: the screen ReGPU shows while it searches / compiles the game's shaders and builds the seed's
//   pipelines on the first start. 1280x720 RGBA8 drawn with GDI. Owner's concept A ("light beam", 17 Dec canvas):
//   the UEFA intro's star-ball on the horizon under its light beam (Game\data\movies\13.vp6, frame 860), NOBK·ONLINE
//   top left, PREPARING THE GAME in the middle top, a slanted silver progress bar with the count at the bottom.
// - mk9_regpu_boot_art: the same movie's last logo shot (frame 1100) for the pre-game window (nobk_setup.cpp
//   DrawBootArt). mk9_regpu_boot_music: no music (owner, 17 Dec: "müzik hariç").
// The movie is decoded once on a thread of its own (uefa0607_vp6.cpp, FFmpeg's VP6 in C++), from the game folder or
// read in place from a disc image. Nothing of the game is shipped or saved: the frames live in memory only. Movie
// missing or unreadable: the plain navy screen (no error shown).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "mk9_iso.h"
#include "uefa0607_vp6.h"

std::wstring UclGameFolder(); // uefa0607_iso.cpp
std::wstring Mk9GameImage();  // uefa0607_iso.cpp

namespace
{
constexpr int kW = 1280, kH = 720;
constexpr int kBeamFrame = 860, kLogoFrame = 1100; // 13.vp6 (1,371 frames at 29.97 fps)

// ---------------------------------------------------------------- the movie's frames (decoded once)
struct Frames
{
    std::mutex mutex;
    std::vector<uint8_t> beam, logo; // top-down BGRA, kW x kH (the movie is 1280x720)
    int w = 0, h = 0;
    std::atomic<bool> started{ false }, done{ false };
} g_frames;

uint32_t Le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

bool ReadMovie(std::vector<uint8_t>& d)
{
    const std::wstring folder = UclGameFolder();
    FILE* f = nullptr;
    uint64_t off = 0, size = 0;
    if (!folder.empty())
    {
        const std::filesystem::path p = std::filesystem::path(folder) / "data" / "movies" / "13.vp6";
        std::error_code ec;
        size = std::filesystem::file_size(p, ec);
        if (ec || !size)
            return false;
        f = _wfopen(p.c_str(), L"rb");
    }
    else if (const std::wstring image = Mk9GameImage(); !image.empty())
    {
        std::vector<Mk9IsoFile> files;
        if (!Mk9IsoFiles(image, files))
            return false;
        const auto it = std::find_if(files.begin(), files.end(), [](const Mk9IsoFile& x) { return x.name == "data/movies/13.vp6"; });
        if (it == files.end())
            return false;
        off = it->offset;
        size = it->size;
        f = _wfopen(image.c_str(), L"rb");
    }
    if (!f || size > (128ull << 20))
    {
        if (f)
            fclose(f);
        return false;
    }
    d.resize(size_t(size));
    bool ok = false;
    for (int tries = 0; tries < 3 && !ok; tries++) // reads through a share can come back short now and then
        ok = _fseeki64(f, int64_t(off), SEEK_SET) == 0 && fread(d.data(), 1, d.size(), f) == d.size();
    fclose(f);
    return ok;
}

void DecodeThread()
{
    std::vector<uint8_t> d;
    if (ReadMovie(d))
    {
        nascar::vp6::Decoder dec;
        std::vector<uint8_t> bgra;
        bool flipped = true;
        int fi = 0;
        for (size_t p = 0; p + 8 <= d.size() && fi <= kLogoFrame;)
        {
            const uint32_t sz = Le32(&d[p + 4]);
            if (sz < 8 || p + sz > d.size())
                break;
            if (std::memcmp(&d[p], "MVhd", 4) == 0 && sz >= 16)
                flipped = std::memcmp(&d[p + 8], "vp60", 4) == 0;
            else if (std::memcmp(&d[p], "MV0K", 4) == 0 || std::memcmp(&d[p], "MV0F", 4) == 0)
            {
                if (!dec.Decode(&d[p + 8], sz - 8))
                    break;
                if (fi == kBeamFrame || fi == kLogoFrame)
                {
                    dec.ToBgra(bgra, flipped);
                    if (dec.width() == kW && dec.height() == kH)
                    {
                        std::lock_guard lock(g_frames.mutex);
                        (fi == kBeamFrame ? g_frames.beam : g_frames.logo) = bgra;
                        g_frames.w = kW;
                        g_frames.h = kH;
                    }
                }
                fi++;
            }
            p += sz;
        }
    }
    g_frames.done = true;
}

void StartDecode()
{
    if (!g_frames.started.exchange(true))
        std::thread(DecodeThread).detach();
}

// ---------------------------------------------------------------- drawing
void LoadFonts()
{
    static std::once_flag once;
    std::call_once(once, [] {
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const std::filesystem::path root = std::filesystem::path(exe).parent_path();
        std::error_code ec;
        const std::filesystem::path dir =
            std::filesystem::is_directory(root / "resources" / "fonts", ec) ? root / "resources" / "fonts" : root / "fonts";
        for (const wchar_t* f : { L"SairaCondensed-Bold.ttf", L"SairaCondensed-Medium.ttf" })
            AddFontResourceExW((dir / f).c_str(), FR_PRIVATE, nullptr);
    });
}

HFONT Font(int px, int weight)
{
    // GDI's family names of the two files (name ID 1); Saira's capitals are small, so sizes are scaled up a fifth.
    const bool bold = weight >= FW_BOLD;
    return CreateFontW(-(px * 6 / 5), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH,
                       bold ? L"Saira Condensed Condensed" : L"Saira Condensed Medium");
}

void Text(HDC dc, const std::wstring& s, RECT r, int px, int weight, COLORREF c, UINT align)
{
    HFONT f = Font(px, weight);
    HGDIOBJ old = SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), int(s.size()), &r, align | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
    DeleteObject(f);
}

// Darkens rows of the picture towards navy (2, 6, 22): `top` .. `bottom`, strength a0 at top to a1 at bottom.
void Veil(uint8_t* px, int y0, int y1, float a0, float a1)
{
    for (int y = std::max(0, y0); y < std::min(kH, y1); y++)
    {
        const float t = y1 > y0 ? float(y - y0) / float(y1 - y0) : 0.f;
        const float a = a0 + (a1 - a0) * t;
        uint8_t* row = px + size_t(y) * kW * 4;
        for (int x = 0; x < kW; x++)
        {
            uint8_t* p = row + x * 4;
            p[0] = uint8_t(p[0] * (1 - a) + 22 * a);
            p[1] = uint8_t(p[1] * (1 - a) + 6 * a);
            p[2] = uint8_t(p[2] * (1 - a) + 2 * a);
        }
    }
}

std::wstring Thousands(uint32_t v)
{
    std::wstring s = std::to_wstring(v), out;
    for (size_t i = 0; i < s.size(); i++)
    {
        if (i && (s.size() - i) % 3 == 0)
            out += L',';
        out += s[i];
    }
    return out;
}

bool Draw(const wchar_t* title, uint32_t done, uint32_t total, std::vector<uint8_t>& rgba)
{
    LoadFonts();
    StartDecode();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = kW;
    bi.bmiHeader.biHeight = -kH; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dc || !bmp || !bits)
    {
        if (bmp)
            DeleteObject(bmp);
        if (dc)
            DeleteDC(dc);
        return false;
    }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    uint8_t* px = static_cast<uint8_t*>(bits);
    bool art = false;
    {
        std::lock_guard lock(g_frames.mutex);
        if (g_frames.beam.size() == size_t(kW) * kH * 4)
        {
            std::memcpy(px, g_frames.beam.data(), g_frames.beam.size());
            art = true;
        }
    }
    if (art)
    {
        Veil(px, 0, 216, 0.55f, 0.0f);   // the titles stay readable at the top
        Veil(px, 446, kH, 0.0f, 0.85f);  // and the bar at the bottom
    }
    else // the plain screen: navy, lighter in the middle (concept A's colours without the movie)
        for (int y = 0; y < kH; y++)
            for (int x = 0; x < kW; x++)
            {
                const float dx = (x - kW * 0.5f) / (kW * 0.5f), dy = (y - kH * 0.62f) / (kH * 0.6f);
                const float g = std::clamp(1.0f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
                uint8_t* p = px + (size_t(y) * kW + x) * 4;
                p[0] = uint8_t(34 + 120 * g);
                p[1] = uint8_t(10 + 40 * g);
                p[2] = uint8_t(4 + 18 * g);
            }
    SetBkMode(dc, TRANSPARENT);
    Text(dc, L"NOBK\x00B7ONLINE", RECT{ 36, 24, 600, 56 }, 22, FW_BOLD, RGB(255, 255, 255), DT_LEFT | DT_VCENTER);
    Text(dc, L"UEFA Champions League 2006-2007", RECT{ 680, 24, kW - 36, 56 }, 18, FW_MEDIUM, RGB(185, 205, 245),
         DT_RIGHT | DT_VCENTER);
    Text(dc, L"PREPARING THE GAME", RECT{ 0, 104, kW, 160 }, 48, FW_BOLD, RGB(255, 255, 255), DT_CENTER | DT_VCENTER);
    Text(dc, L"First start only: the game's shaders are built once for your graphics card.", RECT{ 0, 160, kW, 190 }, 19,
         FW_MEDIUM, RGB(201, 216, 246), DT_CENTER | DT_VCENTER);

    // The work and its count, the bar (slanted ends like the game's menu bars), the note.
    std::wstring work = title ? title : L"";
    std::wstring count;
    float frac = 0.f;
    if (total)
    {
        frac = std::clamp(float(done) / float(total), 0.f, 1.f);
        count = Thousands(done) + L" / " + Thousands(total) + L"  \x00B7  " + std::to_wstring(int(frac * 100.f + 0.5f)) + L"%";
    }
    const int bx0 = 240, bx1 = kW - 240, by = kH - 96, bh = 10;
    Text(dc, work, RECT{ bx0, by - 40, bx1, by - 8 }, 22, FW_BOLD, RGB(255, 255, 255), DT_LEFT | DT_VCENTER);
    Text(dc, count, RECT{ bx0, by - 40, bx1, by - 8 }, 22, FW_BOLD, RGB(255, 255, 255), DT_RIGHT | DT_VCENTER);
    auto Bar = [&](int x0, int x1, COLORREF c) {
        if (x1 <= x0)
            return;
        POINT pts[4] = { { x0 + 6, by }, { x1, by }, { x1 - 6, by + bh }, { x0, by + bh } };
        HBRUSH b = CreateSolidBrush(c);
        HPEN pen = CreatePen(PS_SOLID, 1, c);
        HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, pen);
        Polygon(dc, pts, 4);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(b);
        DeleteObject(pen);
    };
    Bar(bx0, bx1, RGB(52, 66, 104));
    if (total)
        Bar(bx0, bx0 + int((bx1 - bx0) * frac), RGB(235, 242, 255));
    else // searching: a short piece moving along
    {
        const int span = (bx1 - bx0) / 5;
        const int at = int((GetTickCount64() / 6) % uint64_t(bx1 - bx0 - span));
        Bar(bx0 + at, bx0 + at + span, RGB(159, 194, 255));
    }
    Text(dc, L"Next starts take under a second.", RECT{ 0, by + 22, kW, by + 48 }, 17, FW_MEDIUM, RGB(159, 179, 218),
         DT_CENTER | DT_VCENTER);
    GdiFlush();

    rgba.resize(size_t(kW) * kH * 4);
    for (size_t i = 0; i < size_t(kW) * kH; i++)
    {
        rgba[i * 4 + 0] = px[i * 4 + 2];
        rgba[i * 4 + 1] = px[i * 4 + 1];
        rgba[i * 4 + 2] = px[i * 4 + 0];
        rgba[i * 4 + 3] = 255;
    }
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    return true;
}
} // namespace

// Called when the renderer is set up, so the picture is ready by the time the first-start screen shows (decoding to
// the logo shot takes ~4 s on one core; with the shader compiles running beside it a low-priority thread was too late).
void UclBootArtStart() { StartDecode(); }

// Host::bootScreen (regpu_graphics_system.cpp).
bool UclBootScreen(const wchar_t* title, uint32_t done, uint32_t total, std::vector<uint8_t>& rgba)
{
    return Draw(title, done, total, rgba);
}

// The pre-game window's art (nobk_setup.cpp DrawBootArt): the movie's logo shot, top-down BGRA. False until decoded.
extern "C" __declspec(dllexport) bool mk9_regpu_boot_art(const uint8_t** px, int* w, int* h)
{
    StartDecode();
    std::lock_guard lock(g_frames.mutex);
    if (g_frames.logo.empty())
        return false;
    *px = g_frames.logo.data();
    *w = g_frames.w;
    *h = g_frames.h;
    return true;
}

// No music in UCL 06-07's screens (owner, 17 Dec).
extern "C" __declspec(dllexport) int mk9_regpu_boot_music(int) { return 0; }

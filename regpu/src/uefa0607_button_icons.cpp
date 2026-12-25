// FIFA 07: PlayStation buttons and keyboard keys in the game's own button pictures. [psicons] (22 Dec 2026)
// The menus and help bars take every button from one picture, data/ui/external/ion_sports07/platform/proxy/art/icons.big: 580x232,
// 8_8_8_8, each button in a dark and a light style. ReGPU hands us the decoded picture when it uploads it (Mk9ButtonAtlas,
// Mk9PaintButtons: the names every NOBK port uses) and we draw over the letters in the game's own style: same colours, same shapes,
// so the rows of the game stay as they are. MK9_BUTTON_ICONS (nobk_setup.cpp, the "Button icons" setting), live:
//   "ps"                     cross circle square triangle, L1 R1 L2 R2 L3 R3, options, L / R sticks
//   "kb:a=J;b=K;x=L;...;"    the player's keys
//   anything else            the game's own letters
// The console's logo (the guide button) becomes a house in every mode: no console signs in the PC version.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace
{
constexpr uint32_t kW = 580, kH = 232;
enum Shape : uint8_t { Face, Start, Bumper, Trigger, StickPress, Stick, Guide };
struct Item { const char* key; const char* ps; float x, y; bool dark; Shape shape; };
// key: the SDK's keybind id. ps: what the PlayStation picture says ("cross" ... are drawn). x, y: the middle of the letters.
const Item kItems[] = {
    { "a", "cross", 448, 14, false, Face },      { "b", "circle", 476, 14, false, Face },
    { "x", "square", 504, 14, false, Face },     { "y", "triangle", 532, 14, false, Face },
    { "a", "cross", 448, 42, true, Face },       { "x", "square", 476, 42, true, Face },
    { "b", "circle", 504, 42, true, Face },      { "y", "triangle", 532, 42, true, Face },
    { "start", "options", 421, 11, true, Start }, { "start", "options", 421, 33, false, Start },
    { "left_shoulder", "L1", 21.5f, 93, true, Bumper },   { "right_shoulder", "R1", 61.5f, 93, true, Bumper },
    { "left_shoulder", "L1", 21.5f, 119, false, Bumper }, { "right_shoulder", "R1", 61.5f, 119, false, Bumper },
    { "left_trigger", "L2", 531.5f, 76.5f, true, Trigger },   { "left_trigger", "L2", 563.5f, 76.5f, false, Trigger },
    { "right_trigger", "R2", 531.5f, 109, true, Trigger },    { "right_trigger", "R2", 563.5f, 109, false, Trigger },
    { "lstick_press", "L3", 21, 13.5f, true, StickPress },    { "lstick_press", "L3", 63, 13.5f, false, StickPress },
    { "rstick_press", "R3", 21, 53.5f, true, StickPress },    { "rstick_press", "R3", 63, 53.5f, false, StickPress },
    { "rstick_press", "R3", 21, 153.5f, true, StickPress },   { "rstick_press", "R3", 63, 153.5f, false, StickPress },
    { "lstick_press", "L3", 21, 195.5f, true, StickPress },   { "lstick_press", "L3", 63, 195.5f, false, StickPress },
    { "ls", "L", 165, 27, false, Stick },  { "ls", "L", 273, 27, false, Stick },  { "ls", "L", 327, 27, false, Stick },
    { "ls", "L", 219, 81, true, Stick },   { "ls", "L", 435, 83, false, Stick },  { "ls", "L", 165, 135, true, Stick },
    { "ls", "L", 219, 135, true, Stick },  { "ls", "L", 273, 135, true, Stick },  { "ls", "L", 381, 135, true, Stick },
    { "ls", "L", 489, 137, false, Stick }, { "ls", "L", 111, 189, false, Stick }, { "ls", "L", 219, 189, false, Stick },
    { "ls", "L", 273, 189, true, Stick },  { "ls", "L", 381, 189, true, Stick },
    { "rs", "R", 111, 27, false, Stick },  { "rs", "R", 219, 27, false, Stick },  { "rs", "R", 381, 27, false, Stick },
    { "rs", "R", 111, 81, false, Stick },  { "rs", "R", 165, 81, true, Stick },   { "rs", "R", 273, 81, true, Stick },
    { "rs", "R", 327, 81, true, Stick },   { "rs", "R", 381, 81, true, Stick },   { "rs", "R", 489, 83, true, Stick },
    { "rs", "R", 111, 135, false, Stick }, { "rs", "R", 327, 135, false, Stick }, { "rs", "R", 435, 137, true, Stick },
    { "rs", "R", 165, 189, true, Stick },  { "rs", "R", 327, 189, false, Stick },
    { "guide", "house", 532.5f, 144.5f, true, Guide }, { "guide", "house", 564.5f, 144.5f, false, Guide },
};

std::string IconsEnv()
{
    char v[1024] = {};
    const DWORD n = GetEnvironmentVariableA("MK9_BUTTON_ICONS", v, sizeof(v));
    return n && n < sizeof(v) ? std::string(v, n) : std::string();
}
bool IsKeyboard(const std::string& e) { return e.compare(0, 3, "kb:") == 0; }

std::map<std::string, std::string> ParseKeys(const std::string& e) // "kb:a=J;b=K;" -> {"a": "J", ...}
{
    std::map<std::string, std::string> keys;
    for (size_t p = 3; p < e.size();)
    {
        const size_t end = e.find(';', p), eq = e.find('=', p);
        if (end == std::string::npos || eq == std::string::npos || eq > end)
            break;
        keys[e.substr(p, eq - p)] = e.substr(eq + 1, end - eq - 1);
        p = end + 1;
    }
    return keys;
}

std::wstring KeyLabel(const std::string& key) // the SDK's key name, short enough for a small picture
{
    static const std::map<std::string, const wchar_t*> names = {
        { "Return", L"Ent" }, { "NumpadEnter", L"Ent" }, { "Backspace", L"Bksp" }, { "Escape", L"Esc" }, { "Space", L"Spc" }, { "Delete", L"Del" },
        { "Insert", L"Ins" }, { "PageUp", L"PgU" }, { "PageDown", L"PgD" }, { "Shift", L"Shft" }, { "Control", L"Ctrl" },
        { "Up", L"\u2191" }, { "Down", L"\u2193" }, { "Left", L"\u2190" }, { "Right", L"\u2192" }, { "CapsLock", L"Caps" },
        { "Quote", L"'" }, { "Comma", L"," }, { "Minus", L"-" }, { "Period", L"." }, { "Slash", L"/" }, { "Semicolon", L";" }, { "Plus", L"=" },
        { "LBracket", L"[" }, { "RBracket", L"]" }, { "Backslash", L"\\" }, { "Backtick", L"`" }, { "NumpadPlus", L"+" }, { "NumpadMinus", L"-" },
        { "NumpadStar", L"*" }, { "NumpadSlash", L"/" },
    };
    if (const auto it = names.find(key); it != names.end())
        return it->second;
    if (key.compare(0, 6, "Numpad") == 0 && key.size() == 7)
        return { L'N', wchar_t(key[6]) };
    return std::wstring(key.begin(), key.begin() + std::min<size_t>(key.size(), 4));
}

// Coverage (0..255) of `text` in a w x h box, middle, as large as fits up to `size` pixels.
std::vector<uint8_t> TextCoverage(const std::wstring& text, int w, int h, int size)
{
    constexpr int S = 4; // drawn four times as large, then averaged: clean edges at 10-14 pixels
    std::vector<uint8_t> out(size_t(w) * h, 0);
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc)
        return out;
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w * S, -h * S, 1, 32, BI_RGB };
    void* bits = nullptr;
    if (HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0))
    {
        HGDIOBJ oldBmp = SelectObject(dc, bmp), oldFont = nullptr;
        memset(bits, 0, size_t(w) * h * S * S * 4);
        HFONT font = nullptr;
        for (int px = size * S; px >= 5 * S; px -= 2)
        {
            HFONT next = CreateFontW(-px, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                DEFAULT_PITCH, L"Arial Narrow");
            HGDIOBJ prev = SelectObject(dc, next);
            if (!oldFont)
                oldFont = prev;
            if (font)
                DeleteObject(font);
            font = next;
            SIZE ts{};
            GetTextExtentPoint32W(dc, text.c_str(), int(text.size()), &ts);
            if (ts.cx <= w * S)
                break;
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        TEXTMETRICW tm{};
        GetTextMetricsW(dc, &tm);
        SIZE ts{};
        GetTextExtentPoint32W(dc, text.c_str(), int(text.size()), &ts);
        // capitals sit in the middle: their height is about 0.72 of the em, above the baseline
        const int cap = int((tm.tmHeight - tm.tmInternalLeading) * 0.72f);
        TextOutW(dc, (w * S - ts.cx) / 2, (h * S + cap) / 2 - tm.tmAscent, text.c_str(), int(text.size()));
        GdiFlush();
        const uint8_t* b = static_cast<const uint8_t*>(bits);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                int sum = 0;
                for (int j = 0; j < S; j++)
                    for (int i = 0; i < S; i++)
                        sum += b[((size_t(y) * S + j) * w * S + x * S + i) * 4 + 1];
                out[size_t(y) * w + x] = uint8_t(sum / (S * S));
            }
        SelectObject(dc, oldBmp);
        if (oldFont)
            SelectObject(dc, oldFont);
        if (font)
            DeleteObject(font);
        DeleteObject(bmp);
    }
    DeleteDC(dc);
    return out;
}

struct Canvas
{
    uint8_t* p;
    void Blend(int x, int y, float a, uint8_t v)
    {
        if (x < 0 || y < 0 || x >= int(kW) || y >= int(kH) || a <= 0)
            return;
        uint8_t* d = p + (size_t(y) * kW + x) * 4;
        a = std::min(a, 1.0f);
        for (int c = 0; c < 3; c++)
            d[c] = uint8_t(d[c] + (v - d[c]) * a + 0.5f);
        d[3] = uint8_t(d[3] + (255 - d[3]) * a + 0.5f);
    }
    void Clear(int x0, int y0, int x1, int y1, uint8_t v)
    {
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++)
            {
                uint8_t* d = p + (size_t(y) * kW + x) * 4;
                d[0] = d[1] = d[2] = v;
                d[3] = 0;
            }
    }
    // f(px, py): distance to the edge in pixels, below 0 inside
    template <class F> void Fill(float cx, float cy, float r, uint8_t v, F f)
    {
        for (int y = int(cy - r - 1); y <= int(cy + r + 1); y++)
            for (int x = int(cx - r - 1); x <= int(cx + r + 1); x++)
                Blend(x, y, std::clamp(0.5f - f(x + 0.5f - cx, y + 0.5f - cy), 0.0f, 1.0f), v);
    }
    void Text(const std::wstring& t, float cx, float cy, int w, int h, int size, uint8_t v, bool transposed = false)
    {
        const std::vector<uint8_t> c = TextCoverage(t, w, h, size);
        const int bw = transposed ? h : w, bh = transposed ? w : h, x0 = int(std::lround(cx - bw * 0.5f)), y0 = int(std::lround(cy - bh * 0.5f));
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++)
                Blend(x0 + x, y0 + y, c[transposed ? size_t(x) * w + y : size_t(y) * w + x] / 255.0f, v);
    }
};

float Segment(float x, float y, float ax, float ay, float bx, float by, float r)
{
    const float dx = bx - ax, dy = by - ay, t = std::clamp(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
    return std::hypot(x - ax - t * dx, y - ay - t * dy) - r;
}
float Box(float x, float y, float hx, float hy, float r)
{
    const float qx = std::fabs(x) - (hx - r), qy = std::fabs(y) - (hy - r);
    return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

void PaintSymbol(Canvas& c, const std::string& s, float x, float y, uint8_t ink)
{
    constexpr float r = 0.95f; // half the line
    if (s == "cross")
        c.Fill(x, y, 7, ink, [](float px, float py) {
            return std::min(Segment(px, py, -4, -4, 4, 4, r), Segment(px, py, 4, -4, -4, 4, r)); });
    else if (s == "circle")
        c.Fill(x, y, 7, ink, [](float px, float py) { return std::fabs(std::hypot(px, py) - 5.0f) - r; });
    else if (s == "square")
        c.Fill(x, y, 7, ink, [](float px, float py) { return std::fabs(Box(px, py, 4.3f, 4.3f, 0.3f)) - r; });
    else if (s == "triangle")
        c.Fill(x, y, 8, ink, [](float px, float py) {
            return std::min({ Segment(px, py, 0, -5.6f, 5.1f, 3.2f, r), Segment(px, py, 5.1f, 3.2f, -5.1f, 3.2f, r),
                Segment(px, py, -5.1f, 3.2f, 0, -5.6f, r) }); });
    else if (s == "options")
        c.Fill(x, y, 7, ink, [](float px, float py) {
            return std::min({ Segment(px, py, -4, -3, 4, -3, 0.7f), Segment(px, py, -4, 0, 4, 0, 0.7f), Segment(px, py, -4, 3, 4, 3, 0.7f) }); });
    else if (s == "house")
        c.Fill(x, y, 8, ink, [](float px, float py) {
            const float roof = std::max((std::fabs(px) * 0.77f + (py + 6.0f) * -0.64f) , py + 0.2f) , walls = Box(px, py - 2.2f, 4.2f, 3.0f, 0.4f);
            const float door = Box(px, py - 3.6f, 1.2f, 2.2f, 0.1f);
            return std::max(std::min(roof, walls), -door); });
}
} // namespace

bool Mk9ButtonIconsPS() { return true; } // the guide button is painted in every mode, so the picture always comes to us

// Changes whenever the painted pixels would: the picture is uploaded again when the player picks other icons or another key.
uint64_t Mk9ButtonIconsKey()
{
    uint64_t h = 0xCBF29CE484222325ull;
    for (char ch : IconsEnv())
        h = (h ^ uint8_t(ch)) * 0x100000001B3ull;
    return h | 1;
}

int Mk9ButtonAtlas(const uint8_t* guest, uint32_t width, uint32_t height, uint32_t format)
{
    return guest && width == kW && height == kH && format == 6 /* k_8_8_8_8 */ ? 0 : -1;
}

void Mk9PaintButtons(int atlas, uint8_t* rgba, uint32_t width)
{
    if (atlas != 0 || width != kW)
        return;
    // Is it the picture we know? The discs of a stick: dark at (165, 91), light at (111, 91), nothing at (300, 5).
    auto at = [&](int x, int y) { return rgba + (size_t(y) * kW + x) * 4; };
    if (at(165, 90)[3] < 250 || at(165, 90)[0] > 80 || at(111, 90)[3] < 250 || at(111, 90)[0] < 180 || at(300, 5)[3] != 0)
        return;
    const std::string env = IconsEnv();
    const bool ps = env == "ps", kb = IsKeyboard(env);
    const std::map<std::string, std::string> keys = kb ? ParseKeys(env) : std::map<std::string, std::string>{};
    Canvas c{ rgba };
    if (kb) // the shoulder buttons and triggers have shapes of their own: all of it goes before the keys are drawn
    {
        c.Clear(0, 78, 83, 132, 72);
        c.Clear(516, 54, 580, 131, 72);
    }
    for (const Item& it : kItems)
    {
        const uint8_t face = it.dark ? 36 : 216, ink = it.dark ? 232 : 30, rim = it.dark ? 198 : 72;
        auto wipe = [&](float hx, float hy) { c.Fill(it.x, it.y, std::max(hx, hy), face, [&](float x, float y) { return Box(x, y, hx, hy, 1); }); };
        if (it.shape == Guide)
        {
            c.Fill(it.x, it.y, 12, face, [](float x, float y) { return std::hypot(x, y) - 11.0f; });
            PaintSymbol(c, "house", it.x, it.y, ink);
            continue;
        }
        if (!ps && !kb)
            continue;
        std::wstring label, second;
        if (kb && it.shape == Stick)
        {
            if (it.key[0] == 'r')
                continue; // the right stick has no keys
            auto key = [&](const char* k) { const auto f = keys.find(k); return f == keys.end() ? std::wstring() : KeyLabel(f->second); };
            label = key("lstick_up");
            second = key("lstick_left") + key("lstick_down") + key("lstick_right");
            if (label.size() != 1 || second.size() != 3)
                continue; // long key names do not fit in the disc
        }
        else if (kb)
        {
            const auto f = keys.find(it.key);
            if (f == keys.end() || f->second.empty())
                continue;
            label = KeyLabel(f->second);
        }
        // a key of the keyboard in the game's two colours, over the whole button
        auto cap = [&](float hx, float hy, int cx, int cy) {   // cx, cy: half of the old button, all of it goes
            c.Clear(int(it.x) - cx, int(it.y) - cy, int(it.x) + cx + 1, int(it.y) + cy + 1, rim);
            c.Fill(it.x, it.y, std::max(hx, hy), rim, [&](float x, float y) { return Box(x, y, hx, hy, 4); });
            c.Fill(it.x, it.y, std::max(hx, hy), face, [&](float x, float y) { return Box(x, y, hx - 1.6f, hy - 1.6f, 2.8f); });
        };
        switch (it.shape)
        {
        case Face:
            if (kb)
                cap(12, 12, 13, 13), c.Text(label, it.x, it.y, 19, 18, label.size() > 1 ? 12 : 16, ink);
            else
                c.Fill(it.x, it.y, 10, face, [](float x, float y) { return std::hypot(x, y) - 9.6f; }), PaintSymbol(c, it.ps, it.x, it.y, ink);
            break;
        case Start:
            wipe(6.5f, 5.5f);
            if (kb)
                c.Text(label, it.x, it.y, 17, 12, 10, ink);
            else
                PaintSymbol(c, it.ps, it.x, it.y, ink);
            break;
        case Bumper:
            if (kb)
                cap(17, 11, 18, 12), c.Text(label, it.x, it.y, 28, 16, 15, ink);
            else
                {
                // the letters reach further to the straight side of the button than to its round one
                const float mid = it.ps[0] == 'L' ? 0.9f : -0.9f;
                c.Fill(it.x, it.y, 14, face, [&](float x, float y) { return Box(x - mid, y, 12.3f, 7, 1); });
                c.Text(std::wstring(it.ps, it.ps + 2), it.x, it.y, 24, 16, 16, ink);
            }
            break;
        case Trigger: // these are stored turned (x and y swapped)
            if (kb)
                cap(12.5f, 14, 14, 15), c.Text(label, it.x, it.y, 24, 18, 14, ink, true);
            else
                wipe(6.5f, 9), c.Text(std::wstring(it.ps, it.ps + 2), it.x, it.y, 22, 16, 16, ink, true);
            break;
        case StickPress:
            wipe(10, 7);
            c.Text(kb ? label : std::wstring(it.ps, it.ps + 2), it.x, it.y, 24, 16, 15, ink);
            break;
        case Stick:
            wipe(9.2f, 7);
            if (kb)
            {
                c.Fill(it.x, it.y, 12, face, [](float x, float y) { return std::hypot(x, y) - 11.0f; });
                c.Text(label, it.x, it.y - 5, 10, 10, 10, ink);
                c.Text(second, it.x, it.y + 4, 20, 10, 10, ink);
            }
            else
                c.Text(std::wstring(it.ps, it.ps + 1), it.x, it.y, 16, 16, 16, ink);
            break;
        default:
            break;
        }
    }
}

#ifdef FIFA07_ICONS_TEST
#include <cstdio>
int main(int argc, char** argv) // in.rgba out.rgba (580x232, raw)
{
    std::vector<uint8_t> b(kW * kH * 4);
    FILE* f = fopen(argv[1], "rb"); if (!f || fread(b.data(), 1, b.size(), f) != b.size()) return 1; fclose(f);
    Mk9PaintButtons(0, b.data(), kW);
    f = fopen(argv[2], "wb"); fwrite(b.data(), 1, b.size(), f); fclose(f);
}
#endif

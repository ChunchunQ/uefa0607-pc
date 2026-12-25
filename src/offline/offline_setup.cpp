// UEFA Champions League 2006-2007 PC port, public (offline) build: see offline_setup.h.
#include "offline_setup.h"

#include <cstdlib>
#include <string>
#include <system_error>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/rex_app.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// The settings the ReGPU glue (regpu/src/regpu_graphics_system.cpp) reads by name. Change them in uefa0607.toml.
REXCVAR_DEFINE_STRING(uefa0607_render, "1080p", "Uefa0607", "Render resolution: 720p, 1080p, 1440p or 4k");
REXCVAR_DEFINE_INT32(uefa0607_msaa, 1, "Uefa0607", "Anti-aliasing (MSAA) samples per pixel: 1 (off), 2, 4 or 8 (ReGPU)");
REXCVAR_DEFINE_INT32(uefa0607_frame_rate, 60, "Uefa0607", "Frame rate limit: 30, 60, 120, 144, 165, 180 or 240");
REXCVAR_DEFINE_BOOL(uefa0607_vsync, true, "Uefa0607", "VSync: the screen's refresh rate caps the frame rate");
REXCVAR_DEFINE_BOOL(uefa0607_show_fps, false, "Uefa0607", "Frames per second in the top right corner");
REXCVAR_DEFINE_STRING(uefa0607_upscaler, "off", "Uefa0607",
                      "Upscaling: off, dlaa, dlss_quality, dlss_balanced, dlss_performance (NVIDIA, nvngx_dlss.dll beside the exe)");
REXCVAR_DEFINE_STRING(uefa0607_neural, "off", "Uefa0607",
                      "DLSS 5 neural rendering: off, on (fast model) or full (nvngx_dlssnr.dll beside the exe, NVIDIA RTX)");
REXCVAR_DEFINE_STRING(uefa0607_framegen, "off", "Uefa0607", "Frame generation: off (not in this port)");
REXCVAR_DEFINE_STRING(uefa0607_button_icons, "auto", "Uefa0607", "Button icons: auto, xbox or playstation");
REXCVAR_DEFINE_STRING(uefa0607_game_path, "", "Uefa0607", "The game files: a folder with default.xex (empty: <exe folder>\\Game)");

namespace uefa0607 {
namespace {
std::filesystem::path g_root;

std::string Utf8(const std::filesystem::path& p) {
  const auto u8 = p.u8string();
  return std::string(u8.begin(), u8.end());
}

bool HasGame(const std::filesystem::path& p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p / "default.xex", ec);
}
}  // namespace

void SetSetupFonts(ImFont*, ImFont*) {}
void LoadUiFonts(ImFontAtlas*, ImFont** body, ImFont** title) {
  if (body) *body = nullptr;   // ImGui's own font
  if (title) *title = nullptr;
}

void ConfigurePaths(rex::PathConfig& paths) {
  g_root = rex::filesystem::GetExecutableFolder();
  if (paths.game_data_root.empty()) {   // --game_data_root on the command line wins
    std::filesystem::path game = std::filesystem::u8path(std::string(REXCVAR_GET(uefa0607_game_path)));
    if (!HasGame(game)) game = g_root / "Game";
    paths.game_data_root = game;
  }
  if (rex::cvar::Query<std::string>("user_data_root").empty()) paths.user_data_root = g_root / "userdata";
  if (rex::cvar::Query<std::string>("cache_root").empty()) paths.cache_root = paths.user_data_root / "cache";
  // ReGPU reads its cache folder from these cvars
  rex::cvar::SetFlagByName("user_data_root", Utf8(paths.user_data_root));
  rex::cvar::SetFlagByName("cache_root", Utf8(paths.cache_root));
}

void ApplyStartSettings(rex::RuntimeConfig& config) {
#if defined(_WIN32)
  _putenv_s("REGPU_NO_OVERLAY", "1");   // ReGPU's shader compiler panel stays off
  std::error_code ec;
  const bool regpu = std::filesystem::exists(rex::filesystem::GetExecutableFolder() / "rexgpu-regpu.dll", ec);
  if (regpu && (config.gpu_plugin.empty() || config.gpu_plugin == "regpu")) {
    config.gpu_plugin = "regpu";
    rex::cvar::SetFlagByName("gpu_plugin", "regpu");
    rex::cvar::SetFlagByName("gpu_backend", "d3d12");   // ReGPU on Direct3D 12 (25 Dec 2026)
  }
#endif
  if (config.gpu_plugin.empty()) config.gpu_plugin = "xenos";
  REXLOG_INFO("[uefa0607] offline build: renderer {}", config.gpu_plugin);
}

rex::PathConfig FinalizePaths(const rex::PathConfig& defaults) {
  rex::PathConfig paths = defaults;
  if (!HasGame(paths.game_data_root))
    REXLOG_ERROR("[uefa0607] no default.xex in {}: put the game's files there (README.md)", Utf8(paths.game_data_root));
  else
    REXLOG_INFO("[uefa0607] game files: {}", Utf8(paths.game_data_root));
  rex::cvar::SetFlagByName("uefa0607_game_path", Utf8(paths.game_data_root));
#if defined(_WIN32)
  // the ReGPU glue's first-start shader search reads the game from here
  SetEnvironmentVariableW(L"UEFA0607_GAME_DIR", paths.game_data_root.wstring().c_str());
#endif
  return paths;
}

void CreateSetupUi(rex::ui::ImGuiDrawer*, std::function<rex::input::InputSystem*()>, std::function<void()>) {}
bool SetupUiBlocksInput() { return false; }
void NotePresent() {}
void ApplyNobkTexts(rex::Runtime*) {}

}  // namespace uefa0607

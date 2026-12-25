// uefa0607 - UEFA Champions League 2006-2007 (Xbox 360, EU disc v2) on ReXGlue.
//
// The app: paths and settings (src/offline/offline_setup.cpp in this public build), ReGPU's overlay at Present (ImGui
// dialogs), the quit watchdog.

#pragma once

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/rex_app.h>
#include <rex/input/input_system.h>
#include <rex/system/gpu_plugin.h>
#include <rex/ui/imgui_drawer.h>
#include <rex/ui/windowed_app_context.h>
#include <imgui.h>  // F1 panel fonts (OnConfigureFonts)

#include "offline/offline_setup.h"  // paths and settings (public build: no NOBK.Online part)

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

// [quitwd] if the shutdown is not over 4 s after it began, the process ends at once (settings and the sign-in are
// saved as they change). Euro 2008's window also ignored its first close click without it.
inline void StartQuitWatchdog() {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(4));
    REXLOG_WARN("[uefa0607] shutdown still running after 4 s: ending the process");
    std::_Exit(0);
  }).detach();
}

struct ImFont;
struct ImFontAtlas;
namespace rex { class Runtime; }

inline constexpr const char* kWindowTitle = "UEFA Champions League 2006-2007";

class Uefa0607App : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<Uefa0607App>(new Uefa0607App(ctx, "uefa0607", PPCImageConfig));
  }

  // No launcher: <root>\Game, <root>\userdata and the log are found here (offline_setup.cpp).
  void OnConfigurePaths(rex::PathConfig& paths) override { uefa0607::ConfigurePaths(paths); }

  // The setup / sign-in screen (when the pre-game window could not open) and the F1 panel's SETTINGS tab.
  void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {
    uefa0607::CreateSetupUi(
        drawer,
        [this]() -> rex::input::InputSystem* {
          return runtime() ? static_cast<rex::input::InputSystem*>(runtime()->input_system()) : nullptr;
        },
        [this] { app_context().QuitFromUIThread(); });
  }

  void OnPreSetup(rex::RuntimeConfig& config) override {
    // ReGPU (Direct3D 12) when rexgpu-regpu.dll is beside the exe (offline_setup.cpp)
    uefa0607::ApplyStartSettings(config);
    if (config.gpu_plugin.empty())
      config.gpu_plugin = "xenos";
  }

#if defined(_WIN32)
  // ReGPU (rexgpu-regpu.dll) has no ReXGlue presenter: its own drawer records the ImGui overlays (F1 panel,
  // notices) on the UI thread and ReGPU's Present draws the latest one. (The plugin's exports keep MK9's names.)
  // [confirm] The Vulkan overlay for UCL's glue is written by another chat (port-kit/regpu/vulkan/): until its
  // exports exist this returns nullptr (log: "ReGPU overlay exports missing: no F1 panel") and, because NotePresent()
  // is called from OverlayAtPresent, the Show FPS corner and the button-icon watcher do not run either. Keep these
  // three names, or change them here and in the glue together.
  std::unique_ptr<rex::ui::ImmediateDrawer> OnCreateImmediateDrawer() override {
    HMODULE regpu = GetModuleHandleW(L"rexgpu-regpu.dll");
    if (!regpu)
      return nullptr;
    using CreateFn = rex::ui::ImmediateDrawer* (*)();
    using SetCallbackFn = void (*)(bool (*)(void*, uint32_t, uint32_t), void*);
    auto create = reinterpret_cast<CreateFn>(GetProcAddress(regpu, "mk9_regpu_create_overlay_drawer"));
    auto set_callback =
        reinterpret_cast<SetCallbackFn>(GetProcAddress(regpu, "mk9_regpu_set_overlay_callback"));
    overlay_capture_ = reinterpret_cast<CaptureFn>(GetProcAddress(regpu, "mk9_regpu_overlay_capture"));
    if (!create || !set_callback || !overlay_capture_) {
      REXLOG_WARN("ReGPU overlay exports missing: no F1 panel");
      return nullptr;
    }
    std::unique_ptr<rex::ui::ImmediateDrawer> drawer(create());
    overlay_drawer_ = drawer.get();
    set_callback(&Uefa0607App::OverlayAtPresent, this);
    REXLOG_INFO("ReGPU overlay: ImGui dialogs drawn at Present");
    return drawer;
  }
#endif

  void OnShutdown() override {
#if defined(_WIN32)
    overlay_drawer_ = nullptr;
#endif
    StartQuitWatchdog();
  }

  // F1 panel fonts: the same as the pre-game window (uefa0607::LoadUiFonts, offline_setup.cpp).
  void OnConfigureFonts(ImFontAtlas* atlas) override {
    ImFont* body = nullptr;
    ImFont* title = nullptr;
    uefa0607::LoadUiFonts(atlas, &body, &title);
    uefa0607::SetSetupFonts(body, title);
  }

  // The game files the pre-game screen asked for (offline_setup.cpp), when none were found.
  std::optional<rex::PathConfig> OnFinalizePaths(const rex::PathConfig& defaults,
                                                 std::function<void(rex::PathConfig)> resume) override {
    (void)resume;
    return uefa0607::FinalizePaths(defaults);
  }

  void OnPostSetup() override {
    if (window())
      window()->SetTitle(kWindowTitle);
    uefa0607::ApplyNobkTexts(runtime());  // nothing in the public build
  }

 private:
#if defined(_WIN32)
  using CaptureFn = void (*)(rex::ui::ImmediateDrawer*, uint32_t, uint32_t,
                             void (*)(void*, rex::ui::UIDrawContext&), void*);

  // ReGPU's Present thread: says whether anything is to be drawn and records the next frame on the UI thread.
  static bool OverlayAtPresent(void* user, uint32_t w, uint32_t h) {
    uefa0607::NotePresent();   // the Show FPS corner counts presented frames
    auto* app = static_cast<Uefa0607App*>(user);
    if (!app->overlay_drawer_ || !app->imgui_drawer() || !app->imgui_drawer()->HasDialogs())
      return false;
    if (!app->overlay_capture_pending_.exchange(true)) {
      app->app_context().CallInUIThread([app, w, h] {
        if (app->overlay_drawer_ && app->imgui_drawer())
          app->overlay_capture_(app->overlay_drawer_, w, h,
                                [](void* u, rex::ui::UIDrawContext& ctx) {
                                  static_cast<Uefa0607App*>(u)->imgui_drawer()->Draw(ctx);
                                },
                                app);
        app->overlay_capture_pending_.store(false);
      });
    }
    return true;
  }

  rex::ui::ImmediateDrawer* overlay_drawer_ = nullptr;  // owned by ReXApp
  CaptureFn overlay_capture_ = nullptr;
  std::atomic<bool> overlay_capture_pending_{false};
#endif
};

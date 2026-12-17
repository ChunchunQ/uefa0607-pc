#pragma once
// [nobk-overlay] ReXGlue's ImGui overlays (the F1 panel, invite toasts, achievement toasts) on ReGPU's Vulkan renderer.
// The Vulkan twin of overlay.h (D3D12): the same exports for the game, the same capture, a Vulkan replay.
//
// ReGPU has no ReXGlue presenter, so ReXApp runs its overlays in "detached" mode with the ImmediateDrawer the app returns
// from OnCreateImmediateDrawer: this one. It never draws on the UI thread: the app records ImGui's output there
// (mk9_regpu_overlay_capture, a UIDrawContext with no GPU behind it) and ReGPU's present replays the latest recording
// over the frame (Host::presentOverlayVk, regpu-vk-present-overlay.patch) into the command buffer ReGPU is recording for
// that present. Textures keep their pixels on the CPU and are uploaded at their first replay.
#include <cstdint>

#include <rex/ui/immediate_drawer.h>
#include <rex/ui/presenter.h>

#include "regpu/regpu.h"

namespace glue2gpu
{
// Host::presentOverlayVk. Calls the game's callback on every present (it also counts presents and schedules the capture),
// then draws the latest recording, if the game said something is to be shown.
void OverlayPresentVk(const regpu::PresentOverlayVk& frame);
} // namespace glue2gpu

#ifndef NOBK_OVERLAY_EXPORT
#if defined(_WIN32)
#define NOBK_OVERLAY_EXPORT __declspec(dllexport)
#else
#define NOBK_OVERLAY_EXPORT __attribute__((visibility("default")))
#endif
#endif

// Exports for the game (mk9_app.h looks them up in rexgpu-regpu.dll; the names are the D3D12 glue's, so the game side
// needs no change).
extern "C" NOBK_OVERLAY_EXPORT rex::ui::ImmediateDrawer* mk9_regpu_create_overlay_drawer();
// Called at every present with the back buffer size; returns false when nothing is to be drawn
// (no dialogs open). The game schedules a capture on its UI thread from it.
extern "C" NOBK_OVERLAY_EXPORT void mk9_regpu_set_overlay_callback(bool (*callback)(void* user, uint32_t width,
                                                                                    uint32_t height),
                                                                   void* user);
// Records one ImGui frame: draw() runs ImGuiDrawer::Draw with the given context.
extern "C" NOBK_OVERLAY_EXPORT void mk9_regpu_overlay_capture(rex::ui::ImmediateDrawer* drawer, uint32_t width,
                                                              uint32_t height,
                                                              void (*draw)(void* user, rex::ui::UIDrawContext& ctx),
                                                              void* user);

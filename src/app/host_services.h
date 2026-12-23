#pragma once

// 应用宿主服务：模块只依赖这些指针与窄回调，不持有 App 指针、不访问 App 私有状态。
// 指针在 App 构造期接线，晚创建的 UI 对象在创建后补齐；运行期不再变更。
#include "app/immersive_guard.h"
#include "ui/core/theme/theme.h"
#include "ui/island/island_presentation.h"

#include <windows.h>

#include <functional>

namespace gw {

class ClipboardHistory;
class DockWindow;
class FileStatusCache;
class Graphics;
class IconCache;
class IslandWindow;
class MediaSession;
class MenuWindow;
class PinnedStore;
struct Preferences;
class ScreenshotStore;
class ShellEnvironmentCache;
class TooltipWindow;
class WindowCatalog;

struct AppHostServices {
    HWND* host{nullptr};
    Graphics* graphics{nullptr};
    Preferences* preferences{nullptr};
    ScreenshotStore* screenshots{nullptr};
    ClipboardHistory* clipboard{nullptr};
    IconCache* icons{nullptr};
    WindowCatalog* catalog{nullptr};
    MediaSession* media{nullptr};
    ShellEnvironmentCache* environment{nullptr};
    FileStatusCache* file_status{nullptr};
    DockWindow* dock{nullptr};
    IslandWindow* island{nullptr};
    MenuWindow* menu{nullptr};
    TooltipWindow* tooltip{nullptr};

    // 运行期标志：模块按既有职责读写启动与退出状态
    bool* exiting{nullptr};
    bool* shutting_down{nullptr};
    bool* startup_phase{nullptr};
    bool* system_shutdown{nullptr};

    // 窄动作：由 App 注入的实现承担跨模块编排
    std::function<void(ThemeKind)> set_appearance;
    std::function<void()> begin_exit;
    std::function<void()> rebuild_dock;
    std::function<void(bool)> set_dock_visible;
    std::function<void()> show_tray_menu;
    std::function<ThemeKind()> appearance;
    std::function<const PinnedStore&()> pinned;
    std::function<bool()> guard_present;
    std::function<bool()> guard_enabled;
    std::function<IslandAvailability()> guard_availability;
    std::function<ImmersiveSnapshot()> guard_snapshot;
    std::function<void()> guard_request_probe;
    std::function<void()> guard_notify_display_changed;
    std::function<void()> on_island_exit_cancelled;
    std::function<bool()> settle_startup_island;
    std::function<void(bool)> on_occlusion_changed;
    std::function<void()> sync_backdrop_probe;
    std::function<void()> update_probe_state;
    std::function<void()> request_scene_sample;
    std::function<void()> reset_scene_baselines;
    std::function<void()> reset_island_governor;
    std::function<void()> clear_island_scene_for_suppression;
    std::function<void()> settle_deferred_scene_apply;
    std::function<void()> queue_preferences_save;
    std::function<void()> preload_pinned_icons;
    std::function<void()> schedule_display_configuration_check;
};

}  // namespace gw

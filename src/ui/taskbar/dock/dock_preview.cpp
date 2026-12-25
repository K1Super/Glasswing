#include "ui/taskbar/dock/dock_preview.h"

#include "platform/desktop/shell_environment.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/taskbar/dock/dock_timers.h"
#include "ui/taskbar/model/dock_model.h"

#include <cmath>

namespace gw {
namespace {

// 驻留轮询：离开判定需要覆盖"指针停在原地点击外部窗口"等没有鼠标移动的场景，
// 80ms 节拍只读光标与两个窗口矩形，预览关闭后立即停表。


constexpr int kProbeEveryTicks = 12;
constexpr double kOutsideGraceSeconds = 0.24;
constexpr double kSuppressSeconds = 1.5;
constexpr float kIconSlackDip = 16.0f;
constexpr float kPanelSlackDip = 12.0f;

RECT Inflate(RECT rect, int amount) {
    rect.left -= amount;
    rect.top -= amount;
    rect.right += amount;
    rect.bottom += amount;
    return rect;
}

}  // namespace

DockPreview::DockPreview(Graphics& graphics,
                         HWND dock_window,
                         ShellEnvironmentCache& environment,
                         ThemeKind kind,
                         Tone system_tone)
    : dock_window_(dock_window),
      graphics_(graphics),
      environment_(environment),
      tokens_(ResolveTheme(kind, system_tone, SurfaceRole::Preview)) {}

DockPreview::~DockPreview() {
    StopWatch();
    panel_.reset();
}

bool DockPreview::CreateInstance() {
    // 预览面板与任务栏同属当前主题：首帧就使用已解析的预览角色令牌。
    panel_ = std::make_unique<PreviewWindow>(graphics_, tokens_.kind, tokens_.tone);
    if (!panel_->CreateInstance()) {
        panel_.reset();
        return false;
    }
    panel_->on_activate = [this](HWND window) {
        // 点击卡片先把预览整体撤下，再切换窗口，避免置顶浮层短暂盖住目标
        Dismiss(true);
        if (activate_handler_) {
            activate_handler_(window);
        }
    };
    panel_->on_close = [this](HWND window) {
        if (close_handler_) {
            close_handler_(window);
        }
    };
    panel_->on_context = [this](const DockApp& app, POINT point) {
        Dismiss(true);
        if (context_handler_) {
            context_handler_(app, point);
        }
    };
    panel_->on_exhausted = [this]() {
        // 最后一个窗口消失后短时间内不再自动重开，避免悬停原地反复弹出空面板
        SuppressCurrent();
        Dismiss(true);
    };
    panel_->on_hidden = [this]() {
        if (hidden_handler_) {
            hidden_handler_();
        }
    };
    return true;
}

void DockPreview::SetThemeTokens(const ThemeTokens& tokens, bool animate) {
    tokens_ = tokens;
    if (panel_) {
        panel_->SetThemeTokens(tokens, animate);
    }
}

void DockPreview::SetActivateHandler(std::function<void(HWND)> handler) {
    activate_handler_ = std::move(handler);
}

void DockPreview::SetCloseHandler(std::function<void(HWND)> handler) {
    close_handler_ = std::move(handler);
}

void DockPreview::SetContextHandler(std::function<void(const DockApp&, POINT)> handler) {
    context_handler_ = std::move(handler);
}

void DockPreview::SetHiddenHandler(std::function<void()> handler) {
    hidden_handler_ = std::move(handler);
}

bool DockPreview::Present(const DockApp& app, POINT anchor, const RECT& icon_rect) {
    if (!panel_ || app.windows.empty()) {
        return false;
    }
    if (panel_->occupying() && key_ == app.key && !panel_->leaving()) {
        icon_rect_ = icon_rect;
        panel_->SyncApp(app);
        // SyncApp 可能因最后一个窗口消失而触发收起，此时不能再布防驻留定时器
        if (panel_->occupying()) {
            StartWatch();
            return true;
        }
        return false;
    }
    if (panel_->occupying()) {
        Dismiss(true);
    }
    if (!panel_->Present(app, anchor, environment_.Get())) {
        // 所有窗口都无法提供画面：不打开预览，调用方回退到提示
        key_.clear();
        return false;
    }
    key_ = app.key;
    icon_rect_ = icon_rect;
    foreground_ = GetForegroundWindow();
    outside_since_ = 0.0;
    probe_ticks_ = 0;
    suppressed_key_.clear();
    StartWatch();
    return true;
}

void DockPreview::OnHoverChanged(const DockApp* app) {
    if (!panel_ || !panel_->occupying()) {
        return;
    }
    if (app == nullptr || app->key != key_) {
        Dismiss(true);
    }
}

void DockPreview::OnModelChanged(const DockModel& model) {
    if (!panel_ || !panel_->occupying() || panel_->leaving() || key_.empty()) {
        return;
    }
    const DockApp* app = nullptr;
    for (const auto& candidate : model.apps) {
        if (candidate.key == key_) {
            app = &candidate;
            break;
        }
    }
    if (app == nullptr || !app->running || app->windows.empty()) {
        SuppressCurrent();
        Dismiss(true);
        return;
    }
    panel_->SyncApp(*app);
}

void DockPreview::OnForegroundChanged() {
    if (!panel_ || !panel_->occupying()) {
        return;
    }
    // 前台事件订阅不可用时任务栏会以低频轮询兜底：只有前台句柄真的变化才收起，
    // 否则同一次悬停会被每秒一次的轮询反复打断。
    const HWND foreground = GetForegroundWindow();
    if (foreground == foreground_) {
        return;
    }
    foreground_ = foreground;
    Dismiss(false);
}

void DockPreview::Dismiss(bool immediate) {
    StopWatch();
    outside_since_ = 0.0;
    if (panel_) {
        panel_->Dismiss(immediate);
    }
}

bool DockPreview::OnTimer(UINT timer_id) {
    if (timer_id != dock_timers::kPreviewWatch) {
        return false;
    }
    WatchTick();
    return true;
}

bool DockPreview::occupying() const {
    return panel_ && panel_->occupying();
}

bool DockPreview::holding(const std::wstring& key) const {
    return panel_ && panel_->holding(key);
}

bool DockPreview::suppressed(const std::wstring& key) const {
    return !key.empty() && key == suppressed_key_ &&
           AnimationClockSeconds() < suppressed_until_;
}

void DockPreview::Reanchor(POINT anchor, const RECT& icon_rect) {
    if (!panel_ || !panel_->occupying()) {
        return;
    }
    icon_rect_ = icon_rect;
    panel_->Reanchor(anchor, environment_.Get());
}

void DockPreview::StartWatch() {
    if (timer_active_ || dock_window_ == nullptr) {
        return;
    }
    SetTimer(dock_window_, dock_timers::kPreviewWatch, dock_timers::kPreviewWatchIntervalMs, nullptr);
    timer_active_ = true;
}

void DockPreview::StopWatch() {
    if (!timer_active_) {
        return;
    }
    if (dock_window_ != nullptr) {
        KillTimer(dock_window_, dock_timers::kPreviewWatch);
    }
    timer_active_ = false;
}

void DockPreview::WatchTick() {
    if (!panel_ || !panel_->occupying()) {
        StopWatch();
        return;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    const unsigned dpi = environment_.Get().dpi;
    const float scale = static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;
    const int icon_slack = static_cast<int>(std::lround(kIconSlackDip * scale));
    const int panel_slack = static_cast<int>(std::lround(kPanelSlackDip * scale));
    RECT icon = Inflate(icon_rect_, icon_slack);
    RECT panel_rect = Inflate(panel_->panel_screen_rect(), panel_slack);
    const bool inside = PtInRect(&icon, cursor) != FALSE ||
                        PtInRect(&panel_rect, cursor) != FALSE;
    const double now = AnimationClockSeconds();
    if (inside) {
        outside_since_ = 0.0;
    } else if (outside_since_ <= 0.0) {
        outside_since_ = now;
    } else if (now - outside_since_ >= kOutsideGraceSeconds) {
        Dismiss(false);
        return;
    }
    if (++probe_ticks_ >= kProbeEveryTicks) {
        probe_ticks_ = 0;
        panel_->ProbeThumbnails();
    }
}

void DockPreview::SuppressCurrent() {
    if (key_.empty()) {
        return;
    }
    suppressed_key_ = key_;
    suppressed_until_ = AnimationClockSeconds() + kSuppressSeconds;
}

}  // namespace gw

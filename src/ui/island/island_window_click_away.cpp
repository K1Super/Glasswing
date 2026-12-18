// 灵动岛关闭监听职责：面板展开期间把窗口之外的完整点击翻译成一次关闭。
// 全局按压事件由观察线程投递，本文件只在界面线程消费序号与坐标；
// 钩子安装异步完成，结果到达前由轮询兜底，确认可用后停用轮询。
#include "ui/island/island_window.h"

#include "app/messages.h"
#include "platform/log.h"
#include "ui/island/island_click_away.h"

#include <windows.h>

#include <algorithm>

namespace gw {
namespace {

// 钩子安装结果到达前、或钩子安装失败时的回退周期：
// 采样越密越容易截获短按，但仍无法保证捕获
constexpr UINT kPollFallbackMs = 60;
// 点击容差：按下到释放的位移超过该值视为拖拽，不再当作关闭点击
constexpr float kClickTravelDip = 6.0f;

bool ExceedsClickTravel(POINT press, POINT release, unsigned dpi) {
    const float scale = std::max(static_cast<float>(dpi) / 96.0f, 0.01f);
    const float dx = static_cast<float>(release.x - press.x) / scale;
    const float dy = static_cast<float>(release.y - press.y) / scale;
    return dx * dx + dy * dy > kClickTravelDip * kClickTravelDip;
}

}  // namespace

bool IslandWindow::ScreenPointInside(POINT screen) const {
    RECT window{};
    if (hwnd() == nullptr || GetWindowRect(hwnd(), &window) == FALSE) {
        return false;
    }
    return PtInRect(&window, screen) != FALSE;
}

bool IslandWindow::ClickAwayGestureBusy() const {
    // 拖出会话也属于进行中的手势：全局钩子安装失败回退 60ms 轮询时，
    // 极快的甩出可能在指针离窗后才被首次采样成"窗口外按下"，
    // 不把拖出态计入忙碌会让松手误关面板
    return pressed_ || dragging_scroll_ || seeking_ || drop_active_ || drag_out_active_;
}

void IslandWindow::ArmClickAway() {
    if (click_away_armed_ || hwnd() == nullptr) {
        return;
    }
    click_away_armed_ = true;
    click_away_hook_ = false;
    click_away_press_outside_ = false;
    click_away_drag_seen_ = false;
    click_away_menu_gesture_ = false;
    click_away_press_screen_ = POINT{};
    // 布防瞬间仍按住的键不计入关闭手势：那属于打开面板的这次按压
    click_away_button_down_ = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
                              (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
                              (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
    // 对齐到当前序号：布防之前排队的事件不属于本次展开
    click_away_serial_ = click_away_watch_.serial();
    // 先启用轮询兜底：钩子安装是异步的，界面线程不为它等待，
    // 安装成功的回投到达后再停表
    SetTimer(hwnd(), kClickAwayTimer, kPollFallbackMs, nullptr);
    if (!click_away_watch_.Start(hwnd(), msg::kPointerPress, msg::kPointerReady)) {
        Log::Warn("全局按压观察启动失败，外部点击回退为轮询");
    }
    click_away_session_ = click_away_watch_.session();
}

void IslandWindow::DisarmClickAway() {
    if (!click_away_armed_) {
        return;
    }
    click_away_armed_ = false;
    click_away_press_outside_ = false;
    click_away_drag_seen_ = false;
    click_away_menu_gesture_ = false;
    click_away_hook_ = false;
    KillTimer(hwnd(), kClickAwayTimer);
    click_away_watch_.Stop();
}

void IslandWindow::OnClickAwayEvent(unsigned long long serial) {
    if (!click_away_armed_ || serial <= click_away_serial_) {
        return;
    }
    click_away_serial_ = serial;
    // 事件载荷按序号取回：界面线程即使积压多条消息，也不会把后一次点击的坐标
    // 当成前一次使用，导致按下与释放的判断错配
    const PointerWatch::Sample sample = click_away_watch_.For(serial);
    if (sample.serial != serial) {
        return;
    }
    const bool expanded = state_ == IslandState::Expanded;
    if (sample.event == PointerWatch::Event::Down) {
        click_away_drag_seen_ = false;
        if (ContextMenuOpen()) {
            // 这次按压属于面板菜单：菜单自己负责关闭，不关闭面板
            click_away_menu_gesture_ = true;
            click_away_press_outside_ = false;
            return;
        }
        click_away_menu_gesture_ = false;
        // 按下在窗口外只算候选：期间若拖入文件，释放时不关闭面板
        click_away_press_outside_ = IsOutsidePressEligible(
            expanded, ClickAwayGestureBusy(), ScreenPointInside(sample.screen));
        if (click_away_press_outside_) {
            click_away_press_screen_ = sample.screen;
        }
        return;
    }
    if (click_away_menu_gesture_) {
        click_away_menu_gesture_ = false;
        click_away_press_outside_ = false;
        click_away_drag_seen_ = false;
        return;
    }
    const bool dragged =
        click_away_press_outside_ &&
        ExceedsClickTravel(click_away_press_screen_, sample.screen, dpi());
    const bool dismiss =
        click_away_press_outside_ &&
        ShouldDismissOnOutsideRelease(expanded, ClickAwayGestureBusy(), click_away_drag_seen_,
                                      dragged);
    click_away_press_outside_ = false;
    click_away_drag_seen_ = false;
    if (dismiss) {
        Dismiss();
    }
}

void IslandWindow::PollClickAway() {
    if (!click_away_armed_ || click_away_hook_ || state_ != IslandState::Expanded) {
        click_away_button_down_ = false;
        return;
    }
    const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
                      (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
                      (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
    POINT cursor{};
    GetCursorPos(&cursor);
    if (down && !click_away_button_down_) {
        click_away_drag_seen_ = false;
        if (ContextMenuOpen()) {
            click_away_menu_gesture_ = true;
            click_away_press_outside_ = false;
        } else {
            click_away_menu_gesture_ = false;
            click_away_press_outside_ = IsOutsidePressEligible(
                state_ == IslandState::Expanded, ClickAwayGestureBusy(),
                ScreenPointInside(cursor));
        }
    } else if (!down && click_away_button_down_) {
        if (click_away_menu_gesture_) {
            click_away_menu_gesture_ = false;
            click_away_press_outside_ = false;
            click_away_drag_seen_ = false;
            click_away_button_down_ = false;
            return;
        }
        // 轮询只能取到释放之后的指针位置，松手后的移动会被误判成拖拽，
        // 因此回退路径不做位移判定，优先保证这次点击能够关闭
        const bool dismiss =
            click_away_press_outside_ &&
            ShouldDismissOnOutsideRelease(state_ == IslandState::Expanded,
                                          ClickAwayGestureBusy(), click_away_drag_seen_,
                                          false);
        click_away_press_outside_ = false;
        click_away_drag_seen_ = false;
        if (dismiss) {
            Dismiss();
        }
    }
    click_away_button_down_ = down;
}

bool IslandWindow::OnMessage(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result) {
    if (message == WM_SETCURSOR && drag_out_active_) {
        // 拖拽期间光标保持普通箭头：指针回到岛上也不切换手型或禁止光标
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        result = TRUE;
        return true;
    }
    if (message == msg::kPointerPress) {
        OnClickAwayEvent(static_cast<unsigned long long>(wparam));
        result = 0;
        return true;
    }
    if (message == msg::kPointerReady) {
        // 只接受本次布防的安装结果：收起后排队的结果不能作用于下一次展开
        if (click_away_armed_ &&
            static_cast<unsigned long long>(lparam) == click_away_session_) {
            click_away_hook_ = wparam != 0;
            if (click_away_hook_) {
                KillTimer(hwnd(), kClickAwayTimer);
                click_away_button_down_ = false;
            } else {
                Log::Warn("全局按压钩子安装失败，外部点击回退为轮询");
            }
        }
        result = 0;
        return true;
    }
    return false;
}

}  // namespace gw

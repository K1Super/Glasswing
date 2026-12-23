// 灵动岛关闭监听职责：面板展开期间把窗口之外的完整点击翻译成一次关闭。
// 全局按压事件由观察线程投递，本文件只在界面线程消费序号与坐标；
// 钩子安装异步完成，结果到达前由轮询兜底，确认可用后停用轮询。
#include "ui/island/island_click_away_monitor.h"
#include "ui/island/island_window.h"

#include "base/messages.h"
#include "base/log.h"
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

bool IslandClickAwayMonitor::ScreenPointInside(POINT screen) const {
    RECT window{};
    if (owner_.hwnd() == nullptr || GetWindowRect(owner_.hwnd(), &window) == FALSE) {
        return false;
    }
    return PtInRect(&window, screen) != FALSE;
}

bool IslandClickAwayMonitor::ClickAwayGestureBusy() const {
    // 拖出会话也属于进行中的手势：全局钩子安装失败回退 60ms 轮询时，
    // 极快的甩出可能在指针离窗后才被首次采样成"窗口外按下"，
    // 不把拖出态计入忙碌会让松手误关面板
    return owner_.pressed_ || owner_.dragging_scroll_ || owner_.seeking_ || owner_.drop_active_ || owner_.drag_out_active_;
}

void IslandClickAwayMonitor::ArmClickAway() {
    if (owner_.click_away_armed_ || owner_.hwnd() == nullptr) {
        return;
    }
    owner_.click_away_armed_ = true;
    owner_.click_away_hook_ = false;
    owner_.click_away_press_outside_ = false;
    owner_.click_away_drag_seen_ = false;
    owner_.click_away_menu_gesture_ = false;
    owner_.click_away_press_screen_ = POINT{};
    // 布防瞬间仍按住的键不计入关闭手势：那属于打开面板的这次按压
    owner_.click_away_button_down_ = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
                              (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
                              (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
    // 对齐到当前序号：布防之前排队的事件不属于本次展开
    owner_.click_away_serial_ = owner_.click_away_watch_.serial();
    // 先启用轮询兜底：钩子安装是异步的，界面线程不为它等待，
    // 安装成功的回投到达后再停表
    SetTimer(owner_.hwnd(), IslandWindow::kClickAwayTimer, kPollFallbackMs, nullptr);
    if (!owner_.click_away_watch_.Start(owner_.hwnd(), msg::kPointerPress, msg::kPointerReady)) {
        Log::Warn("全局按压观察启动失败，外部点击回退为轮询");
    }
    owner_.click_away_session_ = owner_.click_away_watch_.session();
}

void IslandClickAwayMonitor::DisarmClickAway() {
    if (!owner_.click_away_armed_) {
        return;
    }
    owner_.click_away_armed_ = false;
    owner_.click_away_press_outside_ = false;
    owner_.click_away_drag_seen_ = false;
    owner_.click_away_menu_gesture_ = false;
    owner_.click_away_hook_ = false;
    KillTimer(owner_.hwnd(), IslandWindow::kClickAwayTimer);
    owner_.click_away_watch_.Stop();
}

void IslandClickAwayMonitor::OnClickAwayEvent(unsigned long long serial) {
    if (!owner_.click_away_armed_ || serial <= owner_.click_away_serial_) {
        return;
    }
    owner_.click_away_serial_ = serial;
    // 事件载荷按序号取回：界面线程即使积压多条消息，也不会把后一次点击的坐标
    // 当成前一次使用，导致按下与释放的判断错配
    const PointerWatch::Sample sample = owner_.click_away_watch_.For(serial);
    if (sample.serial != serial) {
        return;
    }
    const bool expanded = owner_.state_ == IslandState::Expanded;
    if (sample.event == PointerWatch::Event::Down) {
        owner_.click_away_drag_seen_ = false;
        if (owner_.menu_controller_.ContextMenuOpen()) {
            // 这次按压属于面板菜单：菜单自己负责关闭，不关闭面板
            owner_.click_away_.NotifyMenuGesture();
            return;
        }
        owner_.click_away_menu_gesture_ = false;
        // 按下在窗口外只算候选：期间若拖入文件，释放时不关闭面板
        owner_.click_away_press_outside_ = IsOutsidePressEligible(
            expanded, owner_.click_away_.ClickAwayGestureBusy(), owner_.click_away_.ScreenPointInside(sample.screen));
        if (owner_.click_away_press_outside_) {
            owner_.click_away_press_screen_ = sample.screen;
        }
        return;
    }
    if (owner_.click_away_menu_gesture_) {
        owner_.click_away_menu_gesture_ = false;
        owner_.click_away_press_outside_ = false;
        owner_.click_away_drag_seen_ = false;
        return;
    }
    const bool dragged =
        owner_.click_away_press_outside_ &&
        ExceedsClickTravel(owner_.click_away_press_screen_, sample.screen, owner_.dpi());
    const bool dismiss =
        owner_.click_away_press_outside_ &&
        ShouldDismissOnOutsideRelease(expanded, owner_.click_away_.ClickAwayGestureBusy(), owner_.click_away_drag_seen_,
                                      dragged);
    owner_.click_away_press_outside_ = false;
    owner_.click_away_drag_seen_ = false;
    if (dismiss) {
        owner_.state_machine_.Dismiss();
    }
}

void IslandClickAwayMonitor::PollClickAway() {
    if (!owner_.click_away_armed_ || owner_.click_away_hook_ || owner_.state_ != IslandState::Expanded) {
        owner_.click_away_button_down_ = false;
        return;
    }
    const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
                      (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
                      (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
    POINT cursor{};
    GetCursorPos(&cursor);
    if (down && !owner_.click_away_button_down_) {
        owner_.click_away_drag_seen_ = false;
        if (owner_.menu_controller_.ContextMenuOpen()) {
            owner_.click_away_.NotifyMenuGesture();
        } else {
            owner_.click_away_menu_gesture_ = false;
            owner_.click_away_press_outside_ = IsOutsidePressEligible(
                owner_.state_ == IslandState::Expanded, owner_.click_away_.ClickAwayGestureBusy(),
                owner_.click_away_.ScreenPointInside(cursor));
        }
    } else if (!down && owner_.click_away_button_down_) {
        if (owner_.click_away_menu_gesture_) {
            owner_.click_away_menu_gesture_ = false;
            owner_.click_away_press_outside_ = false;
            owner_.click_away_drag_seen_ = false;
            owner_.click_away_button_down_ = false;
            return;
        }
        // 轮询只能取到释放之后的指针位置，松手后的移动会被误判成拖拽，
        // 因此回退路径不做位移判定，优先保证这次点击能够关闭
        const bool dismiss =
            owner_.click_away_press_outside_ &&
            ShouldDismissOnOutsideRelease(owner_.state_ == IslandState::Expanded,
                                          owner_.click_away_.ClickAwayGestureBusy(), owner_.click_away_drag_seen_,
                                          false);
        owner_.click_away_press_outside_ = false;
        owner_.click_away_drag_seen_ = false;
        if (dismiss) {
            owner_.state_machine_.Dismiss();
        }
    }
    owner_.click_away_button_down_ = down;
}

bool IslandClickAwayMonitor::OnMessage(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result) {
    if (message == msg::kPointerPress) {
        owner_.click_away_.OnClickAwayEvent(static_cast<unsigned long long>(wparam));
        result = 0;
        return true;
    }
    if (message == msg::kPointerReady) {
        // 只接受本次布防的安装结果：收起后排队的结果不能作用于下一次展开
        if (owner_.click_away_armed_ &&
            static_cast<unsigned long long>(lparam) == owner_.click_away_session_) {
            owner_.click_away_hook_ = wparam != 0;
            if (owner_.click_away_hook_) {
                KillTimer(owner_.hwnd(), IslandWindow::kClickAwayTimer);
                owner_.click_away_button_down_ = false;
            } else {
                Log::Warn("全局按压钩子安装失败，外部点击回退为轮询");
            }
        }
        result = 0;
        return true;
    }
    return false;
}

void IslandClickAwayMonitor::OnClickAwayTimer() {
    // 钩子无法安装时的回退轮询：周期采样按键状态，补上外部点击
    owner_.click_away_.PollClickAway();
}

void IslandClickAwayMonitor::NotifyDragSeen() {
    owner_.click_away_drag_seen_ = true;
}

void IslandClickAwayMonitor::NotifyMenuGesture() {
    owner_.click_away_menu_gesture_ = true;
    owner_.click_away_press_outside_ = false;
}

}  // namespace gw

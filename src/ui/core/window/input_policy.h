#pragma once

#include <atomic>

// 输入与会话的纯策略层：Esc 判定、会话冻结、键盘路由。
// 只依赖普通数据，不触碰窗口与系统句柄，供窗口层调用并可直接穷举单测。
namespace gw::input {

// Esc 判定的正交上下文：层栈与任务阶段分开描述，避免按状态字面顺序混判
struct EscContext {
    bool ime_composing{false};
    bool dragging{false};
    bool submenu_open{false};
    bool menu_open{false};
    bool preview_open{false};
    bool island_expanded{false};
    bool island_peek{false};
};

enum class EscAction {
    None,
    EndIme,
    CancelDrag,
    CloseSubmenu,
    CloseMenu,
    ClosePreview,
    CollapseIsland,
    Consume,
};

// 判定顺序：IME > 拖拽 > 子菜单 > 菜单 > 预览 > 展开 > 速览。
// 拖拽由 OLE 自身处理 Esc，这里只返回 CancelDrag 供调用方确认，不关闭任何层。
inline EscAction ResolveEsc(const EscContext& context) {
    if (context.ime_composing) {
        return EscAction::EndIme;
    }
    if (context.dragging) {
        return EscAction::CancelDrag;
    }
    if (context.submenu_open) {
        return EscAction::CloseSubmenu;
    }
    if (context.menu_open) {
        return EscAction::CloseMenu;
    }
    if (context.preview_open) {
        return EscAction::ClosePreview;
    }
    if (context.island_expanded) {
        return EscAction::CollapseIsland;
    }
    if (context.island_peek) {
        return EscAction::CollapseIsland;
    }
    return EscAction::None;
}

// 会话冻结：锁屏或无法访问输入桌面（UAC 安全桌面、登录界面）时必须冻结，
// 与前台窗口是否属于本进程无关；恢复只由信号归零决定，不做超时猜测。
struct SessionSignals {
    bool locked{false};
    bool input_desktop_accessible{true};
};

inline bool ShouldFreezeSession(const SessionSignals& signals) {
    return signals.locked || !signals.input_desktop_accessible;
}

// 键盘路由：只有岛展开且没有菜单时才把导航键交给岛；
// 其余按键一律放行给系统，避免全局钩子吞掉用户操作。
enum class KeyboardRoute {
    PassThrough,
    IslandNavigation,
    IslandActivate,
    Escape,
};

struct KeyboardContext {
    bool escape{false};
    bool tab{false};
    bool backtab{false};
    bool left{false};
    bool right{false};
    bool up{false};
    bool down{false};
    bool enter{false};
    bool menu_open{false};
    bool preview_open{false};
    bool island_expanded{false};
    bool island_peek{false};
    bool dragging{false};
};

inline KeyboardRoute ResolveKeyboard(const KeyboardContext& context) {
    if (context.escape) {
        return KeyboardRoute::Escape;
    }
    if (context.menu_open || context.dragging) {
        return KeyboardRoute::PassThrough;
    }
    if (!context.island_expanded) {
        return KeyboardRoute::PassThrough;
    }
    if (context.backtab) {
        return KeyboardRoute::IslandNavigation;
    }
    if (context.tab || context.left || context.right || context.up || context.down) {
        return KeyboardRoute::IslandNavigation;
    }
    if (context.enter) {
        return KeyboardRoute::IslandActivate;
    }
    return KeyboardRoute::PassThrough;
}

// 键盘捕获开关：岛展开期间由低级钩子消费导航键，避免系统焦点被同步切换。
// 只由界面线程写、钩子回调读，状态切换与消费判定之间的窗口期最小。
inline std::atomic<bool> g_keyboard_capture{false};
// 指针是否位于岛窗口内：指针在岛上时接管导航键，切到其他应用即放行
inline std::atomic<bool> g_pointer_on_island{false};
// 纯键盘入口是否持有导航：由全局热键或托盘键盘路径开启，
// 面板收起、会话冻结或前台切走后清除；与指针位置互为补充，不要求鼠标存在
inline std::atomic<bool> g_keyboard_entry{false};
// 指针离开岛后清除键盘焦点与 Esc 悬停抑制所需的阈值判定由窗口层负责
// 共享菜单打开状态：菜单持有焦点时钩子必须放行方向键与回车
inline std::atomic<bool> g_menu_open{false};

// 键盘焦点移动：循环步进，空列表保持 -1，不产生无效焦点
inline int StepFocus(int current, int count, int delta) {
    if (count <= 0) {
        return -1;
    }
    if (current < 0 || current >= count) {
        return delta >= 0 ? 0 : count - 1;
    }
    const int next = current + delta;
    if (next < 0) {
        return count - 1;
    }
    if (next >= count) {
        return 0;
    }
    return next;
}

}  // namespace gw::input

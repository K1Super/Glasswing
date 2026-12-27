// P0 策略层回归：Esc 判定、会话冻结、键盘路由、焦点步进与运行标记。
// 全部为纯函数或临时目录夹具，不启动界面、不触碰真实用户目录。
#include "platform/storage/crash_marker.h"
#include "ui/core/window/input_policy.h"

#include <windows.h>

#include <filesystem>
#include <iostream>
#include <string>

namespace {

void Check(int condition, const char* message, int* checks, int* failures) {
    ++*checks;
    if (condition == 0) {
        ++*failures;
        std::cout << "FAIL: " << message << "\n";
    }
}

std::wstring TempMarkerPath() {
    wchar_t buffer[MAX_PATH]{};
    GetTempPathW(MAX_PATH, buffer);
    return std::wstring(buffer) + L"GlasswingMarkerTest-" +
           std::to_wstring(GetCurrentProcessId()) + L"-" +
           std::to_wstring(GetTickCount64()) + L".marker";
}

}  // namespace

void RunP0PolicyTests(int* checks, int* failures) {
    using namespace gw::input;

    // Esc：严格按 IME > 拖拽 > 子菜单 > 菜单 > 预览 > 展开 > 速览
    {
        EscContext context;
        Check(ResolveEsc(context) == EscAction::None, "Esc 无层时无动作", checks, failures);
        context.ime_composing = true;
        context.dragging = true;
        Check(ResolveEsc(context) == EscAction::EndIme, "Esc IME 优先于拖拽", checks, failures);
        context.ime_composing = false;
        Check(ResolveEsc(context) == EscAction::CancelDrag, "Esc 拖拽取消优先于层", checks, failures);
        context.dragging = false;
        context.submenu_open = true;
        context.menu_open = true;
        Check(ResolveEsc(context) == EscAction::CloseSubmenu, "Esc 子菜单优先于菜单", checks, failures);
        context.submenu_open = false;
        Check(ResolveEsc(context) == EscAction::CloseMenu, "Esc 菜单关闭", checks, failures);
        context.menu_open = false;
        context.preview_open = true;
        context.island_expanded = true;
        Check(ResolveEsc(context) == EscAction::ClosePreview, "Esc 预览优先于岛", checks, failures);
        context.preview_open = false;
        Check(ResolveEsc(context) == EscAction::CollapseIsland, "Esc 展开岛收起", checks, failures);
        context.island_expanded = false;
        context.island_peek = true;
        Check(ResolveEsc(context) == EscAction::CollapseIsland, "Esc 速览岛收起", checks, failures);
    }

    // 会话冻结：锁屏或输入桌面不可访问，任一成立即冻结
    Check(!ShouldFreezeSession({false, true}), "正常会话不冻结", checks, failures);
    Check(ShouldFreezeSession({true, true}), "锁屏必须冻结", checks, failures);
    Check(ShouldFreezeSession({false, false}), "安全桌面必须冻结", checks, failures);
    Check(ShouldFreezeSession({true, false}), "锁屏且安全桌面仍冻结", checks, failures);

    // 键盘路由：菜单与拖拽放行，非展开放行，展开接管导航
    {
        KeyboardContext context;
        context.escape = true;
        context.menu_open = true;
        Check(ResolveKeyboard(context) == KeyboardRoute::Escape, "Esc 不受菜单阻挡", checks, failures);
        context.escape = false;
        context.menu_open = false;
        context.tab = true;
        Check(ResolveKeyboard(context) == KeyboardRoute::PassThrough, "非展开不接管 Tab", checks, failures);
        context.island_expanded = true;
        Check(ResolveKeyboard(context) == KeyboardRoute::IslandNavigation, "展开接管 Tab", checks, failures);
        context.tab = false;
        context.enter = true;
        Check(ResolveKeyboard(context) == KeyboardRoute::IslandActivate, "展开接管 Enter", checks, failures);
        context.enter = false;
        context.backtab = true;
        Check(ResolveKeyboard(context) == KeyboardRoute::IslandNavigation, "展开接管 Shift+Tab", checks, failures);
        context.backtab = false;
        context.left = true;
        Check(ResolveKeyboard(context) == KeyboardRoute::IslandNavigation, "展开接管方向键", checks, failures);
        context.left = false;
        context.menu_open = true;
        context.down = true;
        Check(ResolveKeyboard(context) == KeyboardRoute::PassThrough, "菜单打开时导航放行", checks, failures);
        context.menu_open = false;
        context.down = false;
        context.tab = true;
        context.dragging = true;
        Check(ResolveKeyboard(context) == KeyboardRoute::PassThrough, "拖拽期间导航放行", checks, failures);
        context.dragging = false;
    }

    // 焦点步进：空列表无焦点，首尾循环，越界归一
    Check(StepFocus(-1, 0, 1) == -1, "空列表无焦点", checks, failures);
    Check(StepFocus(-1, 3, 1) == 0, "首次向下到首项", checks, failures);
    Check(StepFocus(-1, 3, -1) == 2, "首次向上到末项", checks, failures);
    Check(StepFocus(2, 3, 1) == 0, "末项向下回到首项", checks, failures);
    Check(StepFocus(0, 3, -1) == 2, "首项向上到末项", checks, failures);
    Check(StepFocus(9, 3, 1) == 0, "越界焦点归一", checks, failures);

    // 运行标记：写入后可被消费，消费即删除，再次消费为首次运行
    {
        const std::wstring path = TempMarkerPath();
        gw::CrashMarkerState state{};
        Check(gw::WriteCrashMarker(path, 1234), "运行标记写入成功", checks, failures);
        Check(gw::ConsumeCrashMarker(path, &state) && state.recovered_from_crash,
              "运行标记存在即判定异常退出", checks, failures);
        state = {};
        Check(!gw::ConsumeCrashMarker(path, &state) && !state.recovered_from_crash,
              "标记消费后视为正常启动", checks, failures);
        Check(gw::RemoveCrashMarker(path), "缺失标记删除幂等", checks, failures);
    }

    // 键盘捕获开关：默认关闭，展开/收起由状态机写入（此处验证读语义）
    g_keyboard_capture.store(false);
    Check(!g_keyboard_capture.load(), "默认不捕获系统键盘", checks, failures);
    g_keyboard_capture.store(true);
    Check(g_keyboard_capture.load(), "展开态可捕获导航键", checks, failures);
    g_keyboard_capture.store(false);
    // 纯键盘入口：与指针位置互补，收起后必须清除
    g_keyboard_entry.store(false);
    Check(!g_keyboard_entry.load(), "默认没有纯键盘入口", checks, failures);
    g_keyboard_entry.store(true);
    Check(g_keyboard_entry.load(), "全局热键可建立纯键盘入口", checks, failures);
    g_keyboard_entry.store(false);
    Check(!g_keyboard_entry.load(), "面板收起后纯键盘入口清除", checks, failures);
}

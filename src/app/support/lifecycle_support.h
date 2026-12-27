#pragma once

// 启动与退场辅助自由函数：无状态，仅依赖 Windows SDK 与下层契约。
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace gw::app_support {

unsigned RemainingMs(uint64_t deadline);

// 退出前清理时机：拖出模态期间只登记待办，等拖动收口后才允许修改条带与轮询；
// 若退出在收口前被取消，收口时不再执行清理，保持界面原状。
struct ExitCleanupPlan {
    bool run_now{false};
    bool defer{false};
};

constexpr ExitCleanupPlan PlanExitCleanup(bool drag_out_active, bool exiting) {
    if (drag_out_active) {
        return ExitCleanupPlan{false, true};
    }
    return ExitCleanupPlan{exiting, false};
}

// 安装器与卸载器以 --quit 请求常驻实例正常退出：
// 走窗口消息完成完整关闭流程，覆盖或删除文件前不会残留进程占用。
bool HasQuitArgument();

std::wstring CurrentModulePath();
std::wstring ProcessImagePath(DWORD process_id);

struct HostWindowSearch {
    std::wstring target_exe;
    std::vector<HWND> windows;
    std::vector<DWORD> processes;
};

BOOL CALLBACK CollectOwnHostWindows(HWND window, LPARAM data);

// 退出请求协议：0 没有同路径实例，1 已全部退出，2 超时仍有实例。
// 只关闭与本进程同一可执行文件的常驻实例：安装副本与其他副本同时运行时，
// 安装器与卸载器不会被无关实例干扰，返回码也能准确判定本安装是否已释放文件。
int QuitMatchingInstances();

void ActivateTopLevelWindow(HWND window);

// 事件层预过滤：工具窗口、带 owner 的辅助窗口不会成为任务栏条目，
// 其创建与销毁事件直接丢弃，避免鼠标提示这类高频窗口引发目录枚举
bool IsLikelyTaskbarWindow(HWND window);

}  // namespace gw::app_support

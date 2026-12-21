#pragma once

// 沉浸场景纯判定：把系统通知状态与前台窗口表面事实翻译为抑制判定，
// 并提供无锁、纯时间注入的迟滞状态机。本模块不依赖 Win32 与全局状态。
#include <array>
#include <cstdint>
#include <string_view>

namespace gw {

struct ScreenRect {
    int32_t left{0};
    int32_t top{0};
    int32_t right{0};
    int32_t bottom{0};
};

// 单个候选窗口的表面事实：有效性、层级类别、生命周期状态与可见外框。
struct WindowSurfaceFacts {
    bool valid{false};
    bool shell_window{false};
    // 任务切换器/任务视图等瞬时外壳：它只改变视图，不代表全屏会话结束
    bool task_switcher{false};
    bool own_process{false};
    bool visible{false};
    bool minimized{false};
    bool cloaked{false};
    bool has_caption{false};
    bool resizable_frame{false};
    bool maximized{false};
    ScreenRect frame{};
};

struct ForegroundFacts {
    bool known{false};
    bool on_target_monitor{false};
    WindowSurfaceFacts primary{};
    // 主候选的所有者链，按由近到远顺序填充
    std::array<WindowSurfaceFacts, 4> owners{};
    int owner_count{0};
};

struct ImmersiveEvidence {
    uint64_t timestamp_ms{0};
    bool quns_query_ok{false};
    uint32_t notification_state{0};
    bool target_valid{false};
    ScreenRect target_monitor{};
    ForegroundFacts foreground{};
};

enum class ImmersiveReason : uint32_t {
    None = 0,
    D3dFullscreen = 1u << 0,
    PresentationMode = 1u << 1,
    GeometricFullscreen = 1u << 2,
};

struct ImmersiveVerdict {
    bool raw_suppressed{false};
    uint32_t reasons{0};
    // 日志用：几何/前台事实是否构成主显示器全屏
    bool foreground_fullscreen{false};
    // 系统处于锁屏/屏保/非活动会话：不可判定，状态机保持原态
    bool session_unavailable{false};
    // 前台是任务切换器/任务视图：切换视图期间同样不可判定，状态机保持原态
    bool transient_shell_session{false};
    // 实时分流依据：几何或 D3D 实际占用主显示器（不含演示模式）
    bool session_occluding{false};
};

// 专用外壳类精确匹配；不排除 UWP 根窗口与宿主框架窗口。
bool IsImmersiveShellChromeClass(std::wstring_view class_name);

// 任务切换器与任务视图等瞬时会话外壳精确匹配；桌面与任务栏不属于此列。
bool IsTaskSwitcherChromeClass(std::wstring_view class_name);

// 可见外框相对目标显示器的覆盖率判定；无效矩形返回 false。
bool CoversAtLeast(const ScreenRect& frame, const ScreenRect& monitor, double fraction);

ImmersiveVerdict EvaluateImmersive(const ImmersiveEvidence& evidence);

// 迟滞状态机：首帧正向立即进入；连续负向满 exit_hold_ms 才退出。
// next_wake_ms 为 0 表示无需唤醒；非 0 时为退出到期时刻，调用方必须到期后先重新采样再 Update。
class ImmersiveStateMachine {
public:
    bool Update(const ImmersiveVerdict& verdict,
                uint64_t now_ms,
                uint64_t exit_hold_ms,
                uint64_t* next_wake_ms);
    // 显示配置变化时从调用时刻重新起算退出保持；正向或未抑制时无操作
    void RestartExitHold(uint64_t now_ms);
    bool suppressed() const { return suppressed_; }
    uint32_t reasons() const { return reasons_; }
    void Reset();

private:
    bool suppressed_{false};
    uint32_t reasons_{0};
    bool exit_pending_{false};
    uint64_t exit_since_ms_{0};
};

}  // namespace gw

#pragma once

// 沉浸场景纯判定：把系统通知状态、前台窗口与会话事实翻译为三值证据，
// 并提供无锁、纯时间注入的迟滞状态机。本模块不依赖 Win32 与全局状态。
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace gw {

// 切换器覆盖层类目数量：与 SwitchOverlayClasses() 的列表长度一致。
inline constexpr int kSwitchOverlayClassCount = 3;

// 结算期结束后仍需连续负向满该时长才退出抑制。
inline constexpr uint64_t kImmersiveExitHoldMs = 600;
// 任务切换结算期：切换会话期间持续刷新，切换结束后的负向不立即计时。
inline constexpr uint64_t kSwitchSettleMs = 1200;
// 会话窗口被系统收起时的中性上限，防止永久抑制。
inline constexpr uint64_t kSessionRestoreNeutralMaxMs = 4000;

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

enum class ImmersiveEvidenceKind { Positive, Negative, Neutral };

enum class ImmersiveNeutralReason : uint32_t {
    None = 0,
    PlatformUnavailable = 1u << 0,  // 锁屏、屏保、非活动快速用户切换
    SwitchSession = 1u << 1,        // 切换器覆盖层可见，或前台链路是切换器外壳
    SessionRestore = 1u << 2,       // 记忆会话窗口被系统收起或正在还原
};

constexpr uint32_t NeutralReasonBit(ImmersiveNeutralReason reason) {
    return static_cast<uint32_t>(reason);
}

struct ImmersiveEvidence {
    uint64_t timestamp_ms{0};
    bool quns_query_ok{false};
    uint32_t notification_state{0};
    bool target_valid{false};
    ScreenRect target_monitor{};
    ForegroundFacts foreground{};
    // 覆盖层可见即构成切换会话，与前台归属无关
    bool switch_overlay_visible{false};
    // 进入抑制时记录的全屏窗口：用于识别系统收起与还原
    bool session_known{false};
    bool session_in_foreground_chain{false};
    WindowSurfaceFacts session_window{};
};

enum class ImmersiveReason : uint32_t {
    None = 0,
    D3dFullscreen = 1u << 0,
    PresentationMode = 1u << 1,
    GeometricFullscreen = 1u << 2,
    SessionOccupation = 1u << 3,  // 前台在其他显示器、会话窗口仍覆盖主屏
};

struct ImmersiveVerdict {
    ImmersiveEvidenceKind evidence{ImmersiveEvidenceKind::Negative};
    uint32_t neutral_reasons{0};  // ImmersiveNeutralReason 位
    uint32_t reasons{0};          // ImmersiveReason 位
    // 日志用：几何/前台事实是否构成主显示器全屏
    bool foreground_fullscreen{false};
    // 实时分流依据：几何、D3D 或副屏前台下的会话覆盖是否实际占用主显示器
    bool session_occluding{false};
    // 提供正向的候选序号：0 主候选，1..4 owner，-1 表示无
    int session_index{-1};
};

struct ImmersiveTiming {
    uint64_t exit_hold_ms{kImmersiveExitHoldMs};
    uint64_t switch_settle_ms{kSwitchSettleMs};
    uint64_t session_restore_max_ms{kSessionRestoreNeutralMaxMs};
};

// 专用外壳类精确匹配；不排除 UWP 根窗口与宿主框架窗口。
bool IsImmersiveShellChromeClass(std::wstring_view class_name);

// 任务切换器与任务视图等瞬时会话外壳精确匹配；桌面与任务栏不属于此列。
bool IsTaskSwitcherChromeClass(std::wstring_view class_name);

// 实际渲染切换界面的覆盖层类目；桌面、任务栏、缩略图与输入法不属于此列。
bool IsSwitchOverlayClass(std::wstring_view class_name);
std::span<const std::wstring_view> SwitchOverlayClasses();

// 可见外框相对目标显示器的覆盖率判定；无效矩形返回 false。
bool CoversAtLeast(const ScreenRect& frame, const ScreenRect& monitor, double fraction);

// 可见外框是否覆盖目标显示器（含 2 物理像素容差）；不判断窗口资格。
bool ImmersiveSurfaceCoversMonitor(const WindowSurfaceFacts& surface,
                                   const ScreenRect& monitor);

// 切换器覆盖层的纯判定输入：Win32 采集层只负责填充事实。
struct SwitchOverlayFacts {
    bool valid{false};
    bool visible{false};
    bool cloaked{false};
    bool own_process{false};
    bool has_frame{false};
    bool is_foreground{false};
};

// 覆盖层候选是否成立：可见、未 cloak、非本进程、有可见外框，且自身为前台或切换修饰键按下。
bool AcceptSwitchOverlay(const SwitchOverlayFacts& facts, bool switch_modifier_held);

// 是否允许条件重扫：仅在存在切换风险时枚举，正常全屏会话保持零枚举。
bool ShouldRescanSwitchOverlay(bool switch_modifier_held, bool evidence_would_be_positive);

// 覆盖层缓存能否继续使用：句柄存活，且未记录进程或进程一致。
bool SwitchOverlayCacheUsable(bool window_alive,
                              uint32_t cached_process_id,
                              uint32_t current_process_id);

ImmersiveVerdict EvaluateImmersive(const ImmersiveEvidence& evidence);

// 三值证据的迟滞状态机：正向立即进入；负向先经切换结算，再满保持期退出。
// next_wake_ms 为 0 表示无需唤醒；非 0 时为下次必须重采样的截止时刻。
class ImmersiveStateMachine {
public:
    bool Update(const ImmersiveVerdict& verdict,
                uint64_t now_ms,
                const ImmersiveTiming& timing,
                uint64_t* next_wake_ms);
    // 显示配置变化时从调用时刻重新起算结算与保持；未抑制时无操作
    void RestartExitHold(uint64_t now_ms, const ImmersiveTiming& timing);
    bool suppressed() const { return suppressed_; }
    uint32_t reasons() const { return reasons_; }
    void Reset();

private:
    void ClampSettleDeadline(uint64_t now_ms, const ImmersiveTiming& timing);
    bool ResolveRestoreNeutral(const ImmersiveVerdict& verdict,
                               uint64_t now_ms,
                               const ImmersiveTiming& timing,
                               bool* neutral);
    bool ApplyNeutral(uint32_t neutral_reasons,
                      uint64_t now_ms,
                      const ImmersiveTiming& timing,
                      bool restore,
                      uint64_t* next_wake_ms);
    bool ApplyPositive(uint32_t reasons);
    bool ApplyNegative(uint64_t now_ms,
                       const ImmersiveTiming& timing,
                       uint64_t* next_wake_ms);

    bool suppressed_{false};
    uint32_t reasons_{0};
    ImmersiveEvidenceKind last_evidence_{ImmersiveEvidenceKind::Negative};
    bool exit_pending_{false};
    uint64_t exit_since_ms_{0};
    uint64_t settle_until_ms_{0};
    bool restore_pending_{false};
    uint64_t restore_since_ms_{0};
    // 会话还原中性已耗尽上限：同一证据继续到达时按负向处理，直到证据类型改变。
    bool restore_exhausted_{false};
};

}  // namespace gw

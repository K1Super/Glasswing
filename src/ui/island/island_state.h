#pragma once

// 灵动岛十域状态：按域聚合的普通结构体，无窗口依赖、无系统调用。
// 写入者见 docs/top-tier-production-plan.md D3.2；协作者通过构造注入引用访问。
#include "platform/desktop/pointer_watch.h"
#include "platform/media/media_session.h"
#include "base/i18n/strings.h"
#include "ui/core/composition/composition_strip_math.h"
#include "ui/core/motion/entrance_timeline.h"
#include "ui/core/motion/hover_fade.h"
#include "ui/core/motion/logo_motion.h"
#include "ui/core/theme/theme.h"
#include "ui/island/island_layout.h"
#include "ui/island/island_signal.h"

#include <d2d1.h>

#include <cstdint>
#include <string>
#include <vector>

namespace gw {

class ClipboardHistory;
class FileStatusCache;
class IslandClickAwayMonitor;
class IslandContentController;
class IslandContentRenderer;
class IslandDropController;
class IslandDropTarget;
class IslandFeedback;
class IslandGeometry;
class IslandInput;
class IslandMarquee;
class IslandMenuController;
class IslandRenderer;
class IslandSignalPresenter;
class IslandStateMachine;
class IconCache;
class MediaSession;
class MenuWindow;
class ScreenshotStore;
class ShellEnvironmentCache;
class StagingStore;
struct IslandActions;

// 复位变体：Compact 保留窗口可见性；Modal 用于沉浸抑制；Hidden 为硬隐藏。
enum class ResetKind { Compact, Modal, Hidden };

// 延迟命令：拖出模态循环内到达的呈现边沿只入队，收口后统一结算。
struct DeferredCommand {
    enum class Kind { HardHide, ExitHide, PlainHide, ImmersionHide, Restore, QuitBegin };
    Kind kind{Kind::Restore};
    float time_scale{1.0f};
};

// 入队规则：硬隐藏/退出清空队列并拒绝之后的恢复；恢复只取消此前的隐藏；
// 隐藏放弃待定恢复。结算优先级：硬隐藏 > 退出/普通隐藏 > 抑制隐藏 > 恢复。
class DeferredQueue {
public:
    void Clear() { commands_.clear(); }
    bool empty() const { return commands_.empty(); }
    std::size_t size() const { return commands_.size(); }
    void Push(DeferredCommand command);
    // 取出一条按优先级选出的命令并清空队列；空队列返回 false
    bool Resolve(DeferredCommand* command);

private:
    std::vector<DeferredCommand> commands_;
};

// 呈现域：三态形变、入场时间线、自动隐藏位移、闲置与延迟命令。
struct PresentationState {
    void Reset(ResetKind kind);
    // 唤醒收敛：入场与收纳位移直接落到目标态，闲置计时重新起算；
    // 睡眠期间不补帧，避免按睡眠时长瞬间完成或瞬间触发收纳。
    void SettleAfterResume(double now);

    IslandState state_{IslandState::Compact};
    IslandState from_state_{IslandState::Compact};
    IslandState to_state_{IslandState::Compact};
    IslandMetrics metrics_{};
    IslandMetrics metrics_from_{};
    float morph_t_{1.0f};
    double morph_started_{0.0};
    float morph_duration_{0.24f};
    bool morphing_{false};
    EntranceTimeline entrance_{};
    bool exit_slide_pending_{false};
    // 自动隐藏位移：0 为完整呈现，1 为只留顶端边缘条
    float dock_hidden_{0.0f};
    float dock_hidden_target_{0.0f};
    float dock_anim_from_{0.0f};
    float dock_anim_duration_{0.44f};
    double dock_anim_started_{0.0};
    double idle_from_{0.0};
    bool visible_{false};
    bool quitting_{false};
    bool immersive_suppressed_{false};
    // 会话冻结：锁屏、UAC 安全桌面或登录界面期间停帧、拒绝输入与计时
    bool session_frozen_{false};
    LogoMotion logo_motion_{};
    // 拖出模态循环内到达的边沿：只入队，收口后由协调者统一结算
    DeferredQueue deferred_{};
    bool theme_apply_deferred_{false};
};

// 手势域：按下、悬停意图、滚动拖动、seek 与按压快照。
struct GestureState {
    void Reset(ResetKind kind);

    IslandHit pressed_hit_{};
    bool pressed_{false};
    bool press_inside_{false};
    float press_x_{0.0f};
    float press_y_{0.0f};
    float press_scroll_{0.0f};
    // 暂存格按下时的路径快照：拖出只依赖快照，不依赖可能变化的格子索引
    std::wstring pressed_file_;
    bool dragging_scroll_{false};
    float drag_last_y_{0.0f};
    double drag_last_ms_{0.0};
    // 出界起点：每次指针从窗口内移到窗口外都重新记录
    bool outside_seen_{false};
    float outside_origin_x_{0.0f};
    float outside_origin_y_{0.0f};
    bool seeking_{false};
    double seek_fraction_{0.0};
    HoverFade hover_{};
    int hover_id_{-1};
    // 悬停条目索引：列表页为行号，暂存网格页为格子索引
    int hover_row_{-1};
    bool cursor_inside_{false};
    // 键盘焦点索引：与 hover_row_ 同域，指针移动时让位，键盘导航时独占
    int keyboard_index_{-1};
    float cursor_x_{0.0f};
    float cursor_y_{0.0f};
    bool hover_enter_armed_{false};
    bool hover_leave_armed_{false};
    bool hover_audit_armed_{false};
    // 悬停意图锚点：只有明显位移才重新计时，小幅抖动不打断展开
    float hover_intent_x_{0.0f};
    float hover_intent_y_{0.0f};
    bool hover_intent_valid_{false};
    double hover_inside_since_{0.0};
    bool peek_suppressed_{false};
    // 顶端热区：壳体收进屏幕顶端后，光标落在边缘条上即视为与岛交互
    bool top_hot_zone_{false};
    // 恢复展示时若光标已停在岛体上，必须离开再进入才允许悬停速览
    bool resume_hover_guard_{false};
};

// 信号域：复制/截图紧凑提示的相位、文案、退场基准与待定槽。
struct SignalState {
    void Reset(ResetKind kind);

    SignalPhase signal_phase_{SignalPhase::Idle};
    CaptureNotice signal_notice_{};
    SignalText signal_text_{};
    SignalText signal_prev_text_{};
    // 换手退场文案的通知来源：语言切换时据此重建上一条的当前语种文案
    CaptureNotice signal_prev_notice_{};
    double signal_enter_started_{0.0};
    double signal_text_started_{0.0};
    float signal_resident_from_alpha_{1.0f};
    float signal_prev_title_alpha_{0.0f};
    float signal_prev_detail_alpha_{0.0f};
    float signal_prev_title_shift_{0.0f};
    float signal_prev_detail_shift_{0.0f};
    double signal_hold_until_{0.0};
    double signal_exit_started_{0.0};
    SignalFrame signal_exit_start_{};
    double signal_gesture_started_{0.0};
    SignalPendingSlot pending_slot_{};
    // 沉浸抑制期间到达的截图通知：抑制快速退出时恢复补提示
    SignalPendingSlot suppressed_screenshot_slot_{};
    bool signal_has_pending_{false};
    bool woke_for_signal_{false};
    bool signal_interacted_{false};
    bool morph_from_signal_{false};
    double signal_handoff_started_{0.0};
    SignalSnapshot signal_snapshot_{};
    bool has_pending_state_after_handoff_{false};
    IslandState pending_state_after_handoff_{IslandState::Compact};
    bool signal_marquee_frozen_{false};
    double marquee_freeze_started_{0.0};
};

// 反馈域：复制反馈与 toast。
struct FeedbackState {
    void Reset(ResetKind kind);

    std::uint64_t copied_id_{0};
    double copied_until_{0.0};
    // 截图与剪贴板是两套独立 id 空间：复制反馈必须分开保存
    std::uint64_t copied_shot_id_{0};
    double copied_shot_until_{0.0};
    std::wstring toast_text_;
    // Toast 词条来源：语言切换时按 id 重新解析文案；动态文本保持空 id
    i18n::StringId toast_id_{i18n::StringId::Count};
    std::size_t toast_count_{0};
    bool toast_has_count_{false};
    bool toast_success_{false};
    double toast_started_{0.0};
    double toast_until_{0.0};
};

// 内容域：页签、列表滚动、滚动动画与图标请求。
struct ContentState {
    void Reset(ResetKind kind);

    IslandTab tab_{IslandTab::Media};
    float scroll_[kIslandTabCount]{};
    float scroll_target_[kIslandTabCount]{};
    float scroll_velocity_{0.0f};
    double tab_transition_started_{0.0};
    bool tab_transition_active_{false};
    // 最近一次已消费的截图条目结构版本：仅在行索引变化时撤销按下目标
    std::uint64_t shot_structure_revision_{0};
    // 已发起请求的图标键（含尺寸）：DPI 变化后旧键不影响新尺寸的提取
    std::vector<std::wstring> requested_icons_;
};

// 拖放域：外部拖入、拖出模态与临时切页。
struct DropState {
    void Reset(ResetKind kind);

    // 拖出会话状态：active 只在 DoDragDrop 执行期间为真
    bool drag_out_active_{false};
    bool drag_out_blocked_{false};
    bool drop_active_{false};
    bool drop_acceptable_{false};
    std::vector<std::wstring> drop_paths_;
    IslandDropTarget* drop_target_{nullptr};
    bool drop_registered_{false};
    IslandTab drag_previous_tab_{IslandTab::Media};
    bool drag_tab_switched_{false};
};

// 关闭观察域：面板外按下与释放的会话状态。
struct CloseSessionState {
    PointerWatch click_away_watch_{};
    bool click_away_armed_{false};
    bool click_away_hook_{false};
    bool click_away_press_outside_{false};
    bool click_away_drag_seen_{false};
    // 以菜单为起点的按压不关闭面板：菜单自身负责关闭
    bool click_away_menu_gesture_{false};
    bool click_away_button_down_{false};
    POINT click_away_press_screen_{};
    unsigned long long click_away_session_{0};
    unsigned long long click_away_serial_{0};
};

// 菜单会话域：共用玻璃菜单窗口的挂载与打开状态。
struct MenuSessionState {
    MenuWindow* menu_{nullptr};
};

// 外观域：主题解析结果与语义色板。
struct AppearanceState {
    ThemeKind kind_{ThemeKind::Glass};
    Tone system_tone_{Tone::Dark};
    IslandPalette island_{};
};

// 条带请求：由绘制帧登记，DrawCompositorLayers 落地到合成器。
struct MarqueeStripRequest {
    bool visible{false};
    std::wstring title;
    float text_width{0.0f};
    // 滚动窗口：左界贴住身份槽右缘、右界贴住右侧实体（常驻频谱、速览播放键）；
    // 两端由固定淡出收束，窗口内不存在二值裁切线
    float left{0.0f};
    float top{0.0f};
    float width{0.0f};
    float height{0.0f};
    // 静止前缀：窗口左界到文字起点的留白，与静态标题左轴一致，接管瞬间不跳字
    float lead_dip{0.0f};
    // 两端固定淡出宽度：合成器遮罩的唯一输入，必须为非零且不越过中线
    float fade_dip{0.0f};
    D2D1_COLOR_F color{};
    // 媒体在场淡出：条带保持承载，由合成器视口整体调透明度，不重栅格化文字
    float opacity{1.0f};
};

// 轮播域：长曲目标题测宽、条带相位与栅格缓存键。
struct MarqueeState {
    // 相位时钟复位：换标题或内容清空时回到起点，避免沿用上一份内容的相位。
    void ResetPhase(double now);

    std::wstring marquee_title_;
    float marquee_text_width_{0.0f};
    // 标题滚动相位时钟：条带与静态回落共用同一相位；换标题归零，
    // 冻结后从冻结值接续，周期变化按整周期折算，均不产生跳字
    MarqueePhaseClock marquee_phase_clock_{};
    // 本帧标题仍以静态回落参与滚动：条带未接管时保持相位推进
    bool marquee_phase_keep_{false};
    MarqueeStripRequest marquee_request_{};
    bool marquee_content_valid_{false};
    std::wstring marquee_raster_title_;
    float marquee_raster_width_{0.0f};
    float marquee_raster_cycle_{0.0f};
    float marquee_raster_height_{0.0f};
    float marquee_raster_lead_{0.0f};
    unsigned marquee_raster_dpi_{0};
    D2D1_COLOR_F marquee_raster_color_{};
    bool marquee_poll_armed_{false};
    unsigned marquee_poll_ms_{0};
    bool marquee_static_repaint_{false};
    bool marquee_strip_running_{false};
};

// 媒体域：媒体快照、在场相位、退场保留快照、换曲交接、封面接管与 seek 提交窗口。
struct MediaState {
    // media_present/has_artwork 由协调者按当前媒体快照给出：复位即吸附，
    // 避免下一次展示带入场过渡，也不把上一次显示的残影带回来。
    void Reset(ResetKind kind, bool media_present, bool has_artwork);
    // 唤醒收敛：在场与封面过渡直接落到目标态，跨睡眠的乐观播放与 seek 回执作废，
    // 以重订阅后的真实会话为准；不做时间补偿，避免按睡眠时长跳变。
    void SettleAfterResume(double now);

    MediaSnapshotRef media_snapshot_{};
    // 媒体不可用后用于淡出的最后一份在场快照：相位收敛到 0 时释放
    MediaSnapshotRef outgoing_snapshot_{};
    // 换曲交叉淡化的旧内容：过渡结束后释放
    MediaSnapshotRef swap_snapshot_{};
    // 在场相位：0 完全不在场，1 完全在场；handoff 为出现方向的交接上下文
    float presence_{0.0f};
    float presence_target_{0.0f};
    float presence_from_{0.0f};
    double presence_started_{0.0};
    float presence_duration_{0.22f};
    bool presence_handoff_{false};
    // 换曲交接进度：0 旧内容起点，1 新内容稳定；线性推进，曲线只在绘制层应用
    float content_swap_{1.0f};
    double content_swap_started_{0.0};
    // 绘制用标题缓存：按快照与语言解析一次，避免每帧清洗与临时字符串分配
    std::wstring display_title_;
    std::wstring swap_title_;
    // 封面接管身份槽的进度：0 显示徽记，1 显示封面；封面出现或消失按固定时长连续过渡
    float artwork_span_{0.0f};
    float artwork_span_target_{0.0f};
    float artwork_span_from_{0.0f};
    double artwork_span_started_{0.0};
    // 频谱指示的跳动能量：0 为暂停静止基线，1 为按模型自由跳动。
    // valid 为假表示尚未与真实播放态对齐，下一次同步直接吸附，不补过渡。
    float play_visual_{0.0f};
    float play_visual_from_{0.0f};
    float play_visual_target_{0.0f};
    double play_visual_started_{0.0};
    bool play_visual_valid_{false};
    double pending_seek_seconds_{-1.0};
    double pending_seek_until_{0.0};
    bool optimistic_active_{false};
    bool optimistic_playing_{false};
    double optimistic_until_{0.0};
};

struct IslandDomains {
    PresentationState presentation;
    GestureState gesture;
    SignalState signal;
    FeedbackState feedback;
    ContentState content;
    DropState drop;
    CloseSessionState close_session;
    MenuSessionState menu_session;
    AppearanceState appearance;
    MarqueeState marquee;
    MediaState media;
};

// 协作者可用的平台服务：只读引用，生命周期由应用层持有。
struct IslandServices {
    MediaSession& media;
    ClipboardHistory& clipboard;
    ScreenshotStore& screenshots;
    StagingStore& staging;
    IconCache& icons;
    ShellEnvironmentCache& environment;
    FileStatusCache& file_status;
    // 动作表单由应用层在窗口创建后注入，动作触发时必然已就绪
    IslandActions* actions{nullptr};
};

// 协作者之间的窄接口：由协调者在构造完成后一次性接线，禁止跨域直接访问状态。
struct IslandPeers {
    IslandStateMachine* state_machine{nullptr};
    IslandGeometry* geometry{nullptr};
    IslandInput* input{nullptr};
    IslandRenderer* renderer{nullptr};
    IslandContentRenderer* content_renderer{nullptr};
    IslandMarquee* marquee{nullptr};
    IslandSignalPresenter* signal_presenter{nullptr};
    IslandFeedback* feedback{nullptr};
    IslandContentController* content_controller{nullptr};
    IslandDropController* drop_controller{nullptr};
    IslandClickAwayMonitor* click_away{nullptr};
    IslandMenuController* menu_controller{nullptr};
};

}  // namespace gw

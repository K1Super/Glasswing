#pragma once

// 灵动岛窗口契约：对外生命周期与数据回调，对内三态呈现与交互状态。
#include "platform/clipboard_history.h"
#include "platform/icon_cache.h"
#include "platform/media_session.h"
#include "platform/pointer_watch.h"
#include "platform/screenshot_store.h"
#include "platform/staging_store.h"
#include "ui/core/composited_window.h"
#include "ui/core/entrance_timeline.h"
#include "ui/core/hover_fade.h"
#include "ui/core/logo_motion.h"
#include "ui/island/island_layout.h"
#include "ui/island/island_signal.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gw {

class FileStatusCache;
class IslandDropTarget;
class MenuWindow;
class ShellEnvironmentCache;

// 灵动岛与宿主之间的文件暂存动作：存储与持久化由应用层统一处理。
struct IslandActions {
    std::function<void(const std::vector<std::wstring>&)> add_files;
    // 右键菜单移除条目，返回是否真的移除了；拖出移动的条目去留与提示由 finalize_move 负责
    std::function<bool(const std::wstring&)> remove_file;
    // 拖出移动的异步收尾：原数据确认与外壳删除在工作线程执行，
    // 完成后经 NotifyMoveFinalized 回投结果，界面线程全程不阻塞
    std::function<void(const std::wstring&, bool)> finalize_move;
    std::function<void()> clear_files;
    std::function<void(const std::wstring&)> open_path;
    std::function<void(const std::wstring&)> reveal_path;
    // 图标尺寸由窗口按当前 DPI 决定，应用层按尺寸取图并缓存
    std::function<void(const std::wstring&, int)> ensure_file_icon;
    // 拖出模态收口完成：应用层据此结算模态期间延迟的协调器启停。
    std::function<void()> drag_out_finished;
};

// 灵动岛：胶囊、速览、面板三态形变。
// 媒体、截图、剪贴板与文件暂存共用同一无染色透明玻璃表面：不铺底色，
// 桌面内容由合成器逐像素实时透出，材质本身不使用白色或黑色填充。
class IslandWindow : public CompositedWindow {
public:
    IslandWindow(Graphics& graphics,
                 MediaSession& media,
                 ClipboardHistory& clipboard,
                 ScreenshotStore& screenshots,
                 StagingStore& staging,
                 IconCache& icons,
                 ShellEnvironmentCache& environment,
                 FileStatusCache& file_status);
    ~IslandWindow() override;

    bool CreateInstance();
    void SetActions(IslandActions actions);
    // 右键操作面板与任务栏共用同一玻璃菜单窗口
    void AttachMenu(MenuWindow* menu);
    void ShowIsland();
    // time_scale 压缩全部退场时长：关机/注销使用更短的收回节奏
    void HideIsland(float time_scale = 1.0f);
    // 退出流程开始：立即清空并闸停复制/截图提示
    void SetQuitting();
    void Expand();
    // 沉浸抑制：进入后立即失去命中并收回，恢复后由应用层按展示仲裁重新入场。
    void SetImmersiveSuppressed(bool suppressed);
    bool ImmersiveSuppressed() const { return immersive_suppressed_; }
    bool DragOutActive() const { return drag_out_active_; }
    // 拖出模态内的关机取消恢复：只登记继续可见边沿，由收口统一结算。
    void RegisterDeferredRestore();
    // 关机强制隐藏：同步失活并停下全部定时器与钩子；拖出模态期间只登记硬隐藏待定。
    void HardHide();
    // 应用层下发主题与环境光样本；胶囊与面板分别解析，形变时由基类过渡令牌。
    void SetAppearance(ThemeKind kind, Tone system_tone, const SceneSample& capsule_scene,
                       const SceneSample& panel_scene, bool animate);
    void SetSceneSample(const SceneSample& capsule_scene, const SceneSample& panel_scene,
                        bool animate);

    void OnMediaChanged();
    void OnClipboardChanged();
    // 剪贴板写回完成：按真实成功/失败给出反馈，不再以入队成功冒充复制成功
    void OnCopyCompleted();
    // 截图库变化：合并入库结果、刷新缩略图，并回传复制结果
    void OnScreenshotsChanged();
    void OnStagingChanged();
    void OnImagesReady();
    void OnFileStatusChanged();
    // 拖出移动收尾回投：应用层按确认结果决定条目去留，这里只做结果反馈与列表收敛
    void NotifyMoveFinalized(bool moved);
    // 闲置看护：由应用层每秒驱动一次，纯时间判定，不依赖任何交互事件的配对
    void TickIdleWatch();
    // 显示环境快照更新后重新收敛窗口几何：仅在活跃且非形变期应用
    void ApplyEnvironmentGeometry();

    // OLE 拖放目标使用。
    void ExternalDragEnter(std::vector<std::wstring> paths);
    void ExternalDragOver(POINT screen_point, bool acceptable);
    void ExternalDragLeave();
    void ExternalDrop(POINT screen_point, bool acceptable);
protected:
    bool HitTest(POINT client) const override;
    bool IsInteractive(POINT client) const override;
    bool IsBlocked(POINT client) const override;
    bool OverrideCursor(POINT client, LPCWSTR& cursor) const override;
    bool DefersRender() const override;
    void DesiredSurfaceCapacity(int required_width,
                                int required_height,
                                int* capacity_width,
                                int* capacity_height) const override;
    void Draw(Painter& painter, float width_dip, float height_dip) override;
    void OnLeftButtonDown(POINT point) override;
    bool OnLeftButtonUp(POINT point) override;
    void OnRightClick(POINT point) override;
    void OnMouseMove(POINT point) override;
    void OnMouseLeave() override;
    void OnMouseWheel(POINT point, int delta) override;
    void OnTimer(UINT timer_id) override;
    bool OnFrame(float delta_seconds) override;
    void OnDpiChanged(unsigned dpi) override;
    void OnDisplayChange() override;
    void OnSettingChange() override;
    void OnCaptureChanged() override;
    void OnThemeApplied(const ThemeTokens& tokens) override;
    bool OnMessage(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result) override;

private:
    friend class IslandDropTarget;

    // 状态与几何
    void SetState(IslandState next);
    void Dismiss();
    void ResetToCompact();
    void ApplyGeometry();
    bool IsSurfaceActive() const;
    void SuspendForImmersive();
    // 拖出模态结束后的唯一收口：按优先级结算全部延迟展示边沿
    void ApplyDeferredPresentation();
    void UpdateTimelineTimer();
    // 关闭监听：展开期间把窗口外的完整点击翻译成一次关闭
    void ArmClickAway();
    void DisarmClickAway();
    void OnClickAwayEvent(unsigned long long serial);
    void PollClickAway();
    bool ScreenPointInside(POINT screen) const;
    bool ClickAwayGestureBusy() const;
    IslandLayout CurrentLayout() const;
    // 按当前形态解析胶囊/面板令牌；形态切换时由基类做颜色过渡。
    void ApplyRoleTokens(bool animate);
    const MediaSnapshot* MediaNow() const;
    // 媒体常驻胶囊：快照可用即默认展示封面与曲目，无需悬浮或展开
    bool MediaPresent() const;
    // 按当前快照把封面槽目标对齐到有/无封面，缺口存在时按固定时长缓动
    void SyncArtworkSpan(bool animate);
    // 播放态展示值：点击后立即翻转，快照回读或超时后交还真实状态
    bool DisplayPlaying() const;
    // 自动隐藏：闲置后上移只留边缘条；任何悬停、按下、展开都会立即唤出
    bool CanAutoHide() const;
    void RevealFromTop();
    // 收起与恢复共用同一条显式缓动：位移由固定时长驱动，不会瞬移或抢跳
    // force_restart 即使目标相同也从当前进度重新计时（信号唤醒专用）
    void SetDockHidden(float target, float duration = 0.0f, bool force_restart = false);
    // 顶层窗口之间也存在前后次序：展示与展开时重新置顶，保证整个面板在其它窗口之上
    void RaiseAboveAll();
    double DisplayPosition() const;
    double DisplayDuration() const;

    // 命中与交互
    IslandHit ResolveHit(float x, float y) const;
    // 展开面板表面：整个窗口矩形，含圆角之外的透明衬边
    bool ExpandedSurfaceContains(float x, float y) const;
    bool HasPeekContent() const;
    bool IsPressed(const IslandHit& hit) const;
    void UpdateCursorHover(float x, float y);
    void ArmPeekLeaveIfPointerOutside();
    // 悬停巡检：胶囊期兜住漏发的进入/离开，速览期负责自愈收起。
    // 巡检在悬停期间常驻，避免每次鼠标移动都重置系统计时器
    void StartHoverAudit();
    void StopHoverAudit();
    void BeginPress(const IslandHit& hit, float x, float y);
    void ActivateHit(const IslandHit& hit);
    void CancelPress();
    // 暂存格拖出：返回 true 表示手势已被消费（已进入拖拽或已给出失效提示），
    // 返回 false 时调用方回落到滚动判定（触摸端不支持 OLE 拖出）
    bool TryBeginDragOut();
    void ClearInteraction();
    void HandleTab(IslandTab tab);
    void HandleClipboardClick(std::uint64_t id);
    void HandleScreenshotCopy(std::uint64_t id);
    void RemoveClipboardEntry(std::uint64_t id);
    void RemoveScreenshotEntry(std::uint64_t id);
    // 列表页条目数：滚动边界与命中都以该入口为准
    int ItemCountFor(IslandTab tab) const;
    // 卡片与格子右键面板：复制、定位与删除等操作都收敛到同一处
    bool OpenContextMenu(POINT client);
    // 暂存格没有数字 id，菜单回调按路径分发
    void ApplyMenuCommand(int command, IslandTab tab, std::uint64_t entry_id,
                          const std::wstring& path);
    bool ContextMenuOpen() const;
    void CloseContextMenu();
    void ClearList(IslandTab tab);
    bool BeginScrollDrag(float y);
    void UpdateScrollDrag(float y);
    void EndScrollDrag();
    float MaxScrollFor(IslandTab tab) const;
    // 网格页的滚动行步长：大于 0 表示按整行步进并在停手时吸附；
    // 列表页返回 0，保持原有的固定像素步长
    float GridScrollStep(IslandTab tab) const;
    // 图标请求像素：48dip 在缩放显示器上需要更高的源分辨率才不会发虚
    int FileIconPixelSize() const;
    float* ScrollValue(IslandTab tab);
    float* ScrollTarget(IslandTab tab);
    void ClampScrolls();
    void CancelSeek();
    void ShowToast(std::wstring text, bool success);
    // 拖出模态闸门的统一收口：OLE 拖拽循环重入期间禁止重入渲染，
    // 数据变更照常落地，绘制统一由拖拽收尾的 Refresh 一次性补齐
    void RefreshUnlessDragOut();
    // 反馈只有一个定时器：统一按最近到期的截止时间布防
    void ArmFeedbackTimer();
    void ClearToast();
    float ToastAlpha() const;
    void StartFeedbackTimer(UINT milliseconds);
    void RequestFileIcons();
    // 暂存页可见期间的周期状态探测：外部删除在缓存 TTL 内反映到列表
    void PollFileStatus();
    void EnsureDropTarget();
    void ReleaseDropTarget();
    // 拖入时临时切到暂存页，离开或落下后把用户原来的页签还回去
    void RestoreTabAfterDrag();

    // 信号编排与状态机（island_window_signal.cpp）
    void OnCaptureNotices(std::vector<CaptureNotice> notices);
    void EnqueueSignal(const CaptureNotice& notice, double now);
    void PumpSignal(double now);
    void BeginEntering(const CaptureNotice& notice, double now);
    void ResumeFromExit(const CaptureNotice& notice, double now);
    void BeginExit(double now);
    void FinishSignal(double now);
    void AdvanceSignalDeadline(double now);
    bool AdvanceSignalFrame(double now);
    void CancelActiveSignal(bool clear_pending);
    void ClearSignal();
    double NextSignalDeadline() const;
    bool SignalCoversResidentContent() const;
    SignalActiveInput SignalActiveInputAt(double now) const;
    void TriggerSignalGesture(double now);
    void CompensateMarqueeFreeze(double now);

    // 绘制
    void DrawShell(Painter& painter, float width, float height);
    void DrawState(Painter& painter, IslandState state, float alpha, bool incoming);
    // 胶囊与速览共用一套连续布局：t=0 为胶囊，t=1 为速览，
    // 品牌、封面、文字、播放键与进度线在同一个坐标系中连续过渡。
    void DrawPeekMorph(Painter& painter, float t, float y_offset,
                       float content_alpha = 1.0f, float brand_alpha = 1.0f,
                       bool draw_brand = true,
                       float layout_width = -1.0f,
                       bool freeze_marquee = false, double frozen_clock = 0.0);
    void DrawSignal(Painter& painter);
    void DrawSignalTextOverlay(Painter& painter, const SignalSnapshot& snapshot, float alpha);
    void DrawSignalSnapshot(Painter& painter, const SignalSnapshot& snapshot, float alpha,
                            bool include_brand);
    bool IsPeekLadder() const;
    float PeekFormT() const;
    void DrawExpanded(Painter& painter, bool allow_tab_transition);
    void DrawHeader(Painter& painter, const IslandLayout& layout);
    void DrawToast(Painter& painter, const IslandLayout& layout);
    void DrawMedia(Painter& painter, const IslandLayout& layout);
    void DrawClipboard(Painter& painter, const IslandLayout& layout);
    void DrawScreenshots(Painter& painter, const IslandLayout& layout);
    void DrawFiles(Painter& painter, const IslandLayout& layout);
    void DrawPlayGlyph(Painter& painter, const RectF& rect, bool playing,
                       const D2D1_COLOR_F& color, float scale);
    void DrawSkipGlyph(Painter& painter, const RectF& rect, bool forward,
                       const D2D1_COLOR_F& color);
    void DrawFileIcon(Painter& painter, const std::wstring& path, const RectF& rect,
                      float opacity);
    void DrawEmptyMedia(Painter& painter, const IslandLayout& layout);
    // 缺封面的中性占位：双联音符笔画，不复用品牌几何
    void DrawArtworkNote(Painter& painter, const RectF& rect, float alpha);

    static constexpr UINT kHoverEnterTimer = 0x4951;
    static constexpr UINT kHoverLeaveTimer = 0x4952;
    static constexpr UINT kHoverAuditTimer = 0x4957;
    static constexpr UINT kClickAwayTimer = 0x4953;
    static constexpr UINT kTimelineTimer = 0x4954;
    static constexpr UINT kFeedbackTimer = 0x4955;
    // 暂存页可见期间的周期状态探测：外部删除文件后列表会在 TTL 内自行刷新
    static constexpr UINT kFilePollTimer = 0x4956;

    MediaSession& media_;
    ClipboardHistory& clipboard_;
    ScreenshotStore& screenshots_;
    StagingStore& staging_;
    IconCache& icons_;
    ShellEnvironmentCache& environment_;
    FileStatusCache& file_status_;
    IslandActions actions_{};
    MediaSnapshotRef media_snapshot_{};
    ThemeKind kind_{ThemeKind::Adaptive};
    Tone system_tone_{Tone::Dark};
    Tone preferred_tone_{Tone::Dark};
    SceneSample capsule_scene_{};
    SceneSample panel_scene_{};
    IslandPalette island_{};
    // 徽记形态：悬浮振翅、按压收翅、点击脉冲与媒体播放律动
    LogoMotion logo_motion_;

    // 复制 / 截图紧凑提示
    SignalPhase signal_phase_{SignalPhase::Idle};
    CaptureNotice signal_notice_{};
    SignalText signal_text_{};
    SignalText signal_prev_text_{};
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
    // 沉浸抑制期间到达的截图通知：抑制快速退出（如截图工具遮挡被误判）时恢复补提示
    SignalPendingSlot suppressed_screenshot_slot_{};
    bool signal_has_pending_{false};
    bool woke_for_signal_{false};
    bool signal_interacted_{false};
    bool quitting_{false};
    bool immersive_suppressed_{false};
    // 拖出模态循环内到达的边沿只写待定标志，由 ApplyDeferredPresentation 统一结算
    bool immersion_deferred_{false};
    bool hide_deferred_{false};
    bool hide_deferred_exit_{false};
    bool hide_deferred_hard_{false};
    bool restore_deferred_{false};
    float hide_deferred_scale_{1.0f};
    // 恢复展示时若光标已停在岛体上，必须离开再进入才允许悬停速览
    bool resume_hover_guard_{false};
    bool morph_from_signal_{false};
    double signal_handoff_started_{0.0};
    SignalSnapshot signal_snapshot_{};
    bool has_pending_state_after_handoff_{false};
    IslandState pending_state_after_handoff_{IslandState::Compact};
    bool signal_marquee_frozen_{false};
    double marquee_freeze_started_{0.0};

    IslandState state_{IslandState::Compact};
    IslandState from_state_{IslandState::Compact};
    IslandState to_state_{IslandState::Compact};
    IslandMetrics metrics_{};
    IslandMetrics metrics_from_{};
    float morph_t_{1.0f};
    double morph_started_{0.0};
    float morph_duration_{0.24f};
    bool morphing_{false};

    IslandTab tab_{IslandTab::Media};
    // 各列表页共享同一套滚动模型，按页签索引分别保存
    float scroll_[kIslandTabCount]{};
    float scroll_target_[kIslandTabCount]{};
    float scroll_velocity_{0.0f};
    double tab_transition_started_{0.0};
    bool tab_transition_active_{false};
    // 最近一次已消费的截图条目结构版本：仅在行索引变化时撤销按下目标
    std::uint64_t shot_structure_revision_{0};

    HoverFade hover_;
    int hover_id_{-1};
    // 悬停条目索引：列表页为行号，暂存网格页为格子索引，与命中结果同源
    int hover_row_{-1};
    bool cursor_inside_{false};
    float cursor_x_{0.0f};
    float cursor_y_{0.0f};
    bool hover_enter_armed_{false};
    bool hover_leave_armed_{false};
    bool hover_audit_armed_{false};
    // 悬停意图锚点：只有明显位移才重新计时，小幅抖动不打断展开
    float hover_intent_x_{0.0f};
    float hover_intent_y_{0.0f};
    bool hover_intent_valid_{false};
    // 连续在岛内的起点：用于抖动场景的最长悬停兜底
    double hover_inside_since_{0.0};
    bool peek_suppressed_{false};
    // 顶端热区：壳体收进屏幕顶端后，光标落在边缘条上即视为与岛交互；
    // 壳体下滑离开光标的那一瞬间不能判为离岛，否则速览会被吞掉。
    bool top_hot_zone_{false};
    // 关闭监听状态：armed 表示面板展开期间正在观察；
    // press_outside 记录按下发生在窗口外，释放时未拖入文件、位移未超过点击容差才关闭
    PointerWatch click_away_watch_;
    bool click_away_armed_{false};
    bool click_away_hook_{false};
    bool click_away_press_outside_{false};
    bool click_away_drag_seen_{false};
    // 以菜单为起点的按压不关闭面板：菜单自身负责关闭
    bool click_away_menu_gesture_{false};
    bool click_away_button_down_{false};
    POINT click_away_press_screen_{};
    // 本次布防对应的观察会话：只接受同一会话的安装结果
    unsigned long long click_away_session_{0};
    unsigned long long click_away_serial_{0};

    // 自动隐藏位移：0 为完整呈现，1 为只留顶端边缘条；几何由同一进度驱动
    float dock_hidden_{0.0f};
    float dock_hidden_target_{0.0f};
    float dock_anim_from_{0.0f};
    float dock_anim_duration_{0.44f};
    double dock_anim_started_{0.0};
    // 最近一次与灵动岛的真实交互时刻：闲置满计时即自动收起
    double idle_from_{0.0};
    // 入场/退场：自屏幕顶部滑入与向上收回，内容透明度按同一时间线推进
    EntranceTimeline entrance_{IslandEntranceSpec()};
    bool exit_slide_pending_{false};
    static EntranceSpec IslandEntranceSpec();

    // 按下-释放语义：动作在释放时执行，拖动越过后取消点击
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
    // 拖出会话状态：active 只在 DoDragDrop 执行期间为真，同时用于
    // 自身拖放目标拦截与外部点击关闭抑制；blocked 表示本次手势已否决拖出
    bool drag_out_active_{false};
    bool drag_out_blocked_{false};
    // 拖出模态循环内到达的场景光/主题令牌变更：只记录待应用，拖出收尾后一次结算
    bool theme_apply_deferred_{false};
    // 出界起点：每次指针从窗口内移到窗口外都重新记录，
    // 滚动中转出的"继续外移"距离按本次出界起算
    bool outside_seen_{false};
    float outside_origin_x_{0.0f};
    float outside_origin_y_{0.0f};

    bool seeking_{false};
    double seek_fraction_{0.0};
    // 播放键乐观反馈：状态在点击瞬间翻转，等快照回读或超时后交还真实播放态
    bool optimistic_active_{false};
    bool optimistic_playing_{false};
    double optimistic_until_{0.0};

    // 常驻媒体条的长曲目轮播：标题测宽与滚动相位一起缓存
    std::wstring marquee_title_;
    float marquee_text_width_{0.0f};
    double marquee_started_{0.0};
    double marquee_last_{0.0};
    bool marquee_overflow_{false};
    // 上一帧的滚动判定：由关变开时重新锚定相位，避免标题带变窄后从字符串中段起滚
    bool marquee_scrolling_{false};
    // 封面槽可见进度：目标只由快照是否有封面决定，切换按固定时长缓动，
    // 让标题回收/让位的位移连续，避免播放中切歌时跳字
    float artwork_span_{0.0f};
    float artwork_span_target_{0.0f};
    float artwork_span_from_{0.0f};
    double artwork_span_started_{0.0};
    // 提交 seek 后到媒体快照回读之间保持目标位置，避免进度条先回跳再跳到新位置
    double pending_seek_seconds_{-1.0};
    double pending_seek_until_{0.0};

    std::uint64_t copied_id_{0};
    double copied_until_{0.0};
    // 截图与剪贴板是两套独立 id 空间：复制反馈必须分开保存，
    // 否则同号条目会在另一页错误显示「已复制」
    std::uint64_t copied_shot_id_{0};
    double copied_shot_until_{0.0};

    // 右键操作面板：与任务栏共用同一玻璃菜单窗口，未挂载时右键保持收起
    MenuWindow* menu_{nullptr};

    std::wstring toast_text_;
    bool toast_success_{false};
    double toast_started_{0.0};
    double toast_until_{0.0};

    bool drop_active_{false};
    bool drop_acceptable_{false};
    std::vector<std::wstring> drop_paths_;
    // 已发起请求的图标键（含尺寸）：DPI 变化后旧键不影响新尺寸的提取
    std::vector<std::wstring> requested_icons_;
    IslandDropTarget* drop_target_{nullptr};
    bool drop_registered_{false};
    // 拖放临时切页：记录进入拖放前的页签，结束拖放时恢复
    IslandTab drag_previous_tab_{IslandTab::Media};
    bool drag_tab_switched_{false};
    bool visible_{false};
};

}  // namespace gw

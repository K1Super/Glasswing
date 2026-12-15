#pragma once

// 灵动岛窗口契约：对外生命周期与数据回调，对内三态呈现与交互状态。
#include "platform/clipboard_history.h"
#include "platform/icon_cache.h"
#include "platform/media_session.h"
#include "platform/staging_store.h"
#include "ui/core/composited_window.h"
#include "ui/core/hover_fade.h"
#include "ui/core/logo_motion.h"
#include "ui/island/island_layout.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gw {

class FileStatusCache;
class IslandDropTarget;
class ShellEnvironmentCache;

// 灵动岛与宿主之间的文件暂存动作：存储与持久化由应用层统一处理。
struct IslandActions {
    std::function<void(const std::vector<std::wstring>&)> add_files;
    std::function<void(const std::wstring&)> remove_file;
    std::function<void()> clear_files;
    std::function<void(const std::wstring&)> open_path;
    std::function<void(const std::wstring&)> reveal_path;
    std::function<void(const std::wstring&)> ensure_file_icon;
};

// 灵动岛：胶囊、速览、面板三态形变。
// 媒体、剪贴板与文件暂存共用同一无染色透明玻璃表面：不铺底色，
// 桌面内容由合成器逐像素实时透出，材质本身不使用白色或黑色填充。
class IslandWindow : public CompositedWindow {
public:
    IslandWindow(Graphics& graphics,
                 MediaSession& media,
                 ClipboardHistory& clipboard,
                 StagingStore& staging,
                 IconCache& icons,
                 ShellEnvironmentCache& environment,
                 FileStatusCache& file_status,
                 Theme theme);
    ~IslandWindow() override;

    bool CreateInstance();
    void SetActions(IslandActions actions);
    void ShowIsland();
    void HideIsland();
    void Expand();
    void SetTheme(Theme theme);

    void OnMediaChanged();
    void OnClipboardChanged();
    void OnStagingChanged();
    void OnImagesReady();
    void OnFileStatusChanged();
    // 闲置看护：由应用层每秒驱动一次，纯时间判定，不依赖任何交互事件的配对
    void TickIdleWatch();

    // OLE 拖放目标使用。
    void ExternalDragEnter(std::vector<std::wstring> paths);
    void ExternalDragOver(POINT screen_point, bool acceptable);
    void ExternalDragLeave();
    void ExternalDrop(POINT screen_point, bool acceptable);
protected:
    bool HitTest(POINT client) const override;
    bool IsInteractive(POINT client) const override;
    bool IsBlocked(POINT client) const override;
    void Draw(Painter& painter, float width_dip, float height_dip) override;
    void OnLeftButtonDown(POINT point) override;
    bool OnLeftButtonUp(POINT point) override;
    void OnLeftButtonDoubleClick(POINT point) override;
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
    void OnRevealEnded() override;

private:
    friend class IslandDropTarget;

    // 状态与几何
    void SetState(IslandState next);
    void Dismiss();
    void ResetToCompact();
    void ApplyGeometry();
    void UpdateTimelineTimer();
    void UpdateOutsideWatch(bool enabled);
    IslandLayout CurrentLayout() const;
    const MediaSnapshot* MediaNow() const;
    // 媒体常驻胶囊：快照可用即默认展示封面与曲目，无需悬浮或展开
    bool MediaPresent() const;
    // 播放态展示值：点击后立即翻转，快照回读或超时后交还真实状态
    bool DisplayPlaying() const;
    // 自动隐藏：闲置后上移只留边缘条；任何悬停、按下、展开都会立即唤出
    bool CanAutoHide() const;
    void RevealFromTop();
    // 收起与恢复共用同一条显式缓动：位移由固定时长驱动，不会瞬移或抢跳
    void SetDockHidden(float target);
    // 顶层窗口之间也存在前后次序：展示与展开时重新置顶，保证整个面板在其它窗口之上
    void RaiseAboveAll();
    double DisplayPosition() const;
    double DisplayDuration() const;

    // 命中与交互
    IslandHit ResolveHit(float x, float y) const;
    bool HasPeekContent() const;
    bool IsPressed(const IslandHit& hit) const;
    void UpdateCursorHover(float x, float y);
    void ArmPeekLeaveIfPointerOutside();
    void BeginPress(const IslandHit& hit, float y);
    void ActivateHit(const IslandHit& hit);
    void CancelPress();
    void ClearInteraction();
    void HandleTab(IslandTab tab);
    void HandleClipboardClick(std::uint64_t id);
    void ClearList(bool files);
    bool BeginScrollDrag(float y);
    void UpdateScrollDrag(float y);
    void EndScrollDrag();
    float MaxScrollFor(IslandTab tab) const;
    float* ScrollValue(IslandTab tab);
    float* ScrollTarget(IslandTab tab);
    void ClampScrolls();
    void CancelSeek();
    void ShowToast(std::wstring text, bool success);
    void ClearToast();
    float ToastAlpha() const;
    void StartFeedbackTimer(UINT milliseconds);
    void RequestFileIcons();
    void EnsureDropTarget();
    void ReleaseDropTarget();

    // 绘制
    void DrawShell(Painter& painter, float width, float height);
    void DrawState(Painter& painter, IslandState state, float alpha, bool incoming);
    // 胶囊与速览共用一套连续布局：t=0 为胶囊，t=1 为速览，
    // 品牌、封面、文字、播放键与进度线在同一个坐标系中连续过渡。
    void DrawPeekMorph(Painter& painter, float t, float y_offset);
    bool IsPeekLadder() const;
    float PeekFormT() const;
    void DrawExpanded(Painter& painter, bool allow_tab_transition);
    void DrawHeader(Painter& painter, const IslandLayout& layout);
    void DrawToast(Painter& painter, const IslandLayout& layout);
    void DrawMedia(Painter& painter, const IslandLayout& layout);
    void DrawClipboard(Painter& painter, const IslandLayout& layout);
    void DrawFiles(Painter& painter, const IslandLayout& layout);
    void DrawPlayGlyph(Painter& painter, const RectF& rect, bool playing,
                       const D2D1_COLOR_F& color, float scale);
    void DrawSkipGlyph(Painter& painter, const RectF& rect, bool forward,
                       const D2D1_COLOR_F& color);
    void DrawFileRowIcon(Painter& painter, const std::wstring& path, const RectF& rect);
    void DrawEmptyMedia(Painter& painter, const IslandLayout& layout);

    static constexpr UINT kHoverEnterTimer = 0x4951;
    static constexpr UINT kHoverLeaveTimer = 0x4952;
    static constexpr UINT kOutsideTimer = 0x4953;
    static constexpr UINT kTimelineTimer = 0x4954;
    static constexpr UINT kFeedbackTimer = 0x4955;

    MediaSession& media_;
    ClipboardHistory& clipboard_;
    StagingStore& staging_;
    IconCache& icons_;
    ShellEnvironmentCache& environment_;
    FileStatusCache& file_status_;
    IslandActions actions_{};
    MediaSnapshotRef media_snapshot_{};
    Theme theme_{Theme::Dark};
    IslandPalette island_{};
    // 徽记形态：悬浮振翅、按压收翅、点击脉冲与媒体播放律动
    LogoMotion logo_motion_;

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
    float clipboard_scroll_{0.0f};
    float clipboard_target_{0.0f};
    float files_scroll_{0.0f};
    float files_target_{0.0f};
    float scroll_velocity_{0.0f};
    double tab_transition_started_{0.0};
    bool tab_transition_active_{false};

    HoverFade hover_;
    int hover_id_{-1};
    int hover_row_{-1};
    std::wstring selected_file_;
    bool cursor_inside_{false};
    float cursor_x_{0.0f};
    float cursor_y_{0.0f};
    bool hover_enter_armed_{false};
    bool hover_leave_armed_{false};
    bool peek_suppressed_{false};
    bool outside_watch_{false};
    bool outside_button_down_{false};
    bool outside_press_outside_{false};

    // 自动隐藏位移：0 为完整呈现，1 为只留顶端边缘条；几何由同一进度驱动
    float dock_hidden_{0.0f};
    float dock_hidden_target_{0.0f};
    float dock_anim_from_{0.0f};
    float dock_anim_duration_{0.44f};
    double dock_anim_started_{0.0};
    // 最近一次与灵动岛的真实交互时刻：闲置满计时即自动收起
    double idle_from_{0.0};

    // 按下-释放语义：动作在释放时执行，拖动越过后取消点击
    IslandHit pressed_hit_{};
    bool pressed_{false};
    bool press_inside_{false};
    float press_y_{0.0f};
    float press_scroll_{0.0f};
    bool dragging_scroll_{false};
    float drag_last_y_{0.0f};
    double drag_last_ms_{0.0};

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
    // 提交 seek 后到媒体快照回读之间保持目标位置，避免进度条先回跳再跳到新位置
    double pending_seek_seconds_{-1.0};
    double pending_seek_until_{0.0};

    std::uint64_t copied_id_{0};
    double copied_until_{0.0};

    std::wstring toast_text_;
    bool toast_success_{false};
    double toast_started_{0.0};
    double toast_until_{0.0};

    bool drop_active_{false};
    bool drop_acceptable_{false};
    std::vector<std::wstring> drop_paths_;
    std::vector<std::wstring> requested_icons_;
    IslandDropTarget* drop_target_{nullptr};
    bool drop_registered_{false};
    bool visible_{false};
};

}  // namespace gw

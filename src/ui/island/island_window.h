#pragma once

// 灵动岛窗口契约：对外生命周期与数据回调，对内三态呈现与交互状态。
#include "platform/clipboard/clipboard_history.h"
#include "platform/shell/icon_cache.h"
#include "platform/media/media_session.h"
#include "platform/desktop/pointer_watch.h"
#include "platform/capture/screenshot_store.h"
#include "platform/storage/staging_store.h"
#include "ui/core/window/a11y.h"
#include "ui/core/window/composited_window.h"
#include "ui/island/island_host.h"
#include "ui/core/motion/entrance_timeline.h"
#include "ui/core/motion/hover_fade.h"
#include "ui/core/motion/logo_motion.h"
#include "ui/island/island_layout.h"
#include "ui/island/island_signal.h"
#include "ui/island/island_state_machine.h"
#include "ui/island/island_geometry.h"
#include "ui/island/island_input.h"
#include "ui/island/island_renderer.h"
#include "ui/island/island_content_renderer.h"
#include "ui/island/island_marquee.h"
#include "ui/island/island_signal_presenter.h"
#include "ui/island/island_feedback.h"
#include "ui/island/island_content_controller.h"
#include "ui/island/island_drop_controller.h"
#include "ui/island/island_click_away_monitor.h"
#include "ui/island/island_menu_controller.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gw {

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
class MenuWindow;
class ShellEnvironmentCache;

// 灵动岛与宿主之间的文件暂存动作：存储与持久化由应用层统一处理。
struct IslandActions {
    // 返回新增、重复与超限汇总：拖入反馈必须与真实结果一致
    std::function<StagingAddOutcome(const std::vector<std::wstring>&)> add_files;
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
    // 键盘替代：把暂存文件放入剪贴板，cut 为真时携带移动语义
    std::function<void(const std::wstring&, bool)> copy_path_clipboard;
    // 拖出模态收口完成：应用层据此结算模态期间延迟的协调器启停。
    std::function<void()> drag_out_finished;
};

// 灵动岛：胶囊、速览、面板三态形变。
// 媒体、截图、剪贴板与文件暂存共用同一无染色透明玻璃表面：不铺底色，
// 桌面内容由合成器逐像素实时透出，材质本身不使用白色或黑色填充。
class IslandWindow : public CompositedWindow, private IslandHost {
public:
    IslandWindow(Graphics& graphics,
                 MediaSession& media,
                 ClipboardHistory& clipboard,
                 ScreenshotStore& screenshots,
                 StagingStore& staging,
                 IconCache& icons,
                 ShellEnvironmentCache& environment,
                 FileStatusCache& file_status,
                 ThemeKind kind,
                 Tone system_tone);
    ~IslandWindow() override;

    bool CreateInstance();
    void SetActions(IslandActions actions);
    // 右键操作面板与任务栏共用同一玻璃菜单窗口
    void AttachMenu(MenuWindow* menu);
    void ShowIsland();
    bool Expanded() const { return domains_.presentation.state_ == IslandState::Expanded; }
    // 纯键盘入口：全局热键在收起/展开之间切换，并维持不依赖指针的导航接管
    void ToggleKeyboardEntry();
    // time_scale 压缩全部退场时长：关机/注销使用更短的收回节奏
    void HideIsland(float time_scale = 1.0f);
    // 退出流程开始：立即清空并闸停复制/截图提示
    void SetQuitting();
    void Expand();
    // 沉浸抑制：进入后立即失去命中并收回，恢复后由应用层按展示仲裁重新入场。
    void SetImmersiveSuppressed(bool suppressed);
    bool ImmersiveSuppressed() const { return domains_.presentation.immersive_suppressed_; }
    bool DragOutActive() const { return domains_.drop.drag_out_active_; }
    // 拖出模态内的关机取消恢复：只登记继续可见边沿，由收口统一结算。
    void RegisterDeferredRestore();
    // 关机强制隐藏：同步失活并停下全部定时器与钩子；拖出模态期间只登记硬隐藏待定。
    void HardHide();
    // 应用层下发主题与环境光样本；胶囊与面板分别解析，形变时由基类过渡令牌。
    // 外观由应用层下发主题与系统色调，窗口内部按当前状态解析胶囊或面板令牌。
    void SetAppearance(ThemeKind kind, Tone system_tone, bool animate);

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
    // 全局键盘（App 低级钩子）路由到岛：Esc 判定与面板内导航
    void HandleEscape();
    void HandleKeyboardKey(UINT vk, bool shift);
    // 外部中断：锁屏、安全桌面或 Explorer 重启时取消拖出会话
    void CancelDragOut();
    // 会话冻结：冻结期间停帧、拒绝输入与计时；恢复后重置闲置计时
    void SetSessionFrozen(bool frozen);
    bool SessionFrozen() const { return domains_.presentation.session_frozen_; }
    // 显示环境快照更新后重新收敛窗口几何：仅在活跃且非形变期应用
    void ApplyEnvironmentGeometry();
    // 第一批 UIA：页签与当前页签列表条目的纯数据描述（离线可验证）
    a11y::Tree AccessibilityTree() const;
    // 唤醒自愈：媒体过渡与收纳收敛到目标态，条带相位冻结在当前值，
    // 闲置计时重新起算，不做任何睡眠时长补偿
    void OnSystemResume();
    // 退出前清理：停止条带轮询与合成滚动，退场期只保留静态标题，
    // 避免退出过程中残留轮询定时器与视觉树
    void PrepareForExit();

    // OLE 拖放目标使用。
    void ExternalDragEnter(std::vector<std::wstring> paths);
    void ExternalDragOver(POINT screen_point, bool acceptable);
    void ExternalDragLeave();
    void ExternalDrop(POINT screen_point, bool acceptable);
protected:
    bool UsesCompositorSurface() const override { return true; }
    bool HitTest(POINT client) const override;
    bool IsInteractive(POINT client) const override;
    bool IsBlocked(POINT client) const override;
    bool OverrideCursor(POINT client, LPCWSTR& cursor) const override;
    bool DefersRender() const override;
    FrameSceneKind frame_scene_kind() const override { return FrameSceneKind::Island; }
    void DesiredSurfaceCapacity(int required_width,
                                int required_height,
                                int* capacity_width,
                                int* capacity_height) const override;
    void Draw(Painter& painter, float width_dip, float height_dip) override;
    HRESULT DrawCompositorLayers(Painter& painter) override;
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
    void OnLanguageChanged() override;
    bool OnMessage(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result) override;

private:
    // IslandHost：协作者唯一可用的宿主能力，私有继承不进入公开面
    bool interactive() const override;
    PresenceState presence_state() const override;
    void RequestFrames() override;
    void StopFrames() override;
    void Invalidate() override;
    void ApplyGeometry() override;
    void ShowFromHost(const ShowRequest& request) override;
    void HideFromHost(const ExitSpec& exit) override;
    void SlideInFromHost(int hide_offset_px, float duration_seconds) override;
    void ShowNow() override;
    void HideNow() override;
    void ResetTransient(ResetKind kind) override;
    void SetDpiScale(float scale) override;
    unsigned effective_dpi() const override;
    unsigned monitor_dpi() const override;
    void SetMonitorDpi(unsigned dpi) override;
    void NotifyHidden() override;
    void OpenPathAsync(const std::wstring& path) override;
    void CopyEntry(std::uint64_t id) override;
    void RequestThumbnail(std::uint64_t id) override;
    HWND window_handle() const override;
    RECT window_rect() const override;
    void ApplyGlassFrame(float inset_dip, float radius_dip, int x, int y, int width,
                         int height) override;
    void ApplyThemeTokens(const ThemeTokens& tokens, bool animate) override;
    void ResetMouseTracking() override;
    void CancelDeviceRetry() override;
    std::uint64_t graphics_generation() const override;
    Graphics& graphics() override;
    CompositorSurface* compositor_surface() override;

    static EntranceSpec IslandEntranceSpec();

    // 十域状态由协调者持有，协作者按构造注入的引用读写自己的域
    IslandServices services_;
    IslandActions actions_{};
    IslandDomains domains_;
    IslandPeers peers_;

    IslandStateMachine state_machine_;
    IslandGeometry geometry_;
    IslandInput input_;
    IslandRenderer renderer_;
    IslandContentRenderer content_renderer_;
    IslandMarquee marquee_;
    IslandSignalPresenter signal_presenter_;
    IslandFeedback feedback_;
    IslandContentController content_controller_;
    IslandDropController drop_controller_;
    IslandClickAwayMonitor click_away_;
    IslandMenuController menu_controller_;
};

}  // namespace gw

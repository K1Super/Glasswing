#pragma once

#include "ui/core/geometry/geometry.h"
#include "ui/core/render/graphics.h"
#include "ui/core/motion/motion.h"
#include "ui/core/theme/theme.h"
#include "ui/core/theme/theme_transition.h"

#include <windows.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>

namespace gw {

class CompositorSurface;
class Painter;

class CompositedWindow {
public:
    CompositedWindow(Graphics& graphics, std::wstring class_name);
    virtual ~CompositedWindow();

    CompositedWindow(const CompositedWindow&) = delete;
    CompositedWindow& operator=(const CompositedWindow&) = delete;

    bool Create(int x, int y, int width, int height, DWORD ex_style);
    // 直接展示：不播放呈现动画，立即收敛到完整形态并把 presence 置为 Shown。
    // 窗口可见性与 presence 必须同源，否则命中测试与输入守卫会永久失效。
    void Show(int command = SW_SHOWNOACTIVATE);
    void Hide();
    void Destroy();
    void SetBounds(int x, int y, int width, int height);
    void Refresh();
    // 取消尚未触发的设备恢复重试：隐藏与抑制期间不得重新布防定时器。
    void CancelDeviceRetry();

    // 原点呈现：浮层围绕屏幕上的锚点缩放并渐变，从入口位置生长而出、收回入口位置。
    // 圆角窗口区域随窗口矩形同步变化，全程与内容保持同形。
    // 缩放由合成视觉对完整尺寸内容统一施加，窗口逐帧变化不会触发内容重栅格化。
    // 面板等容器使用该形式；提示与预览卡等一次性阅读内容应改用 RevealFadeIn。
    enum class Presence { Hidden, Appearing, Shown, Leaving };
    void RevealIn(POINT anchor_screen,
                  float start_scale = motion::timing::kRevealStartScale,
                  float duration_seconds = motion::timing::kRevealInSeconds);
    // 内容型浮层：入场固定为完整尺寸，只做不透明度淡入，避免逐帧缩放导致内容
    // 重新栅格化抖动；退场途中重新出现只衔接透明度，内容不会被窗口边界裁切。
    void RevealFadeIn(POINT anchor_screen,
                      float duration_seconds = motion::timing::kRevealInSeconds);
    void RevealOut();
    // 跳过退场动画直接消失，用于窗口即将销毁等不能保留动画的场景
    void RevealOutNow();
    Presence presence() const { return presence_; }
    // 逻辑可见：入场中与已呈现均为可见，退场一开始即视为已关闭
    bool presented() const;
    bool leaving() const { return presence_ == Presence::Leaving; }

    // 竖直滑动：窗口从 hide_offset_px 指定的隐藏位置滑入既定位置，
    // 或滑回该位置后隐藏；偏移为正表示隐藏位置在既定位置下方。
    // 时长可由调用方指定，入场编排与联动退场需要与其它窗口对齐节奏。
    void SlideIn(int hide_offset_px,
                 float duration_seconds = motion::timing::kSlideInSeconds);
    // hide_offset_px 为 0 时沿用入场偏移；退场行程大于入场时需要显式给出
    void SlideOut(float duration_seconds = motion::timing::kSlideOutSeconds,
                  int hide_offset_px = 0);

    // 窗口区域只负责把浮层裁成圆角形状，玻璃材质由各窗口按语义色板绘制。
    void SetGlassFrameInset(float inset_dip, float radius_dip);
    // 背板模糊：圆角区域与窗口区域共用同一几何，开启/关闭都由窗口层统一管理。
    // 返回 false 表示系统透明效果关闭或 DWM 拒绝，调用方应切换到哑光材质。
    bool SetBackdropBlur(bool enabled);
    bool backdrop_blur_active() const { return blur_applied_; }

    // 主题令牌由窗口基类统一过渡：颜色只改绘制，不触碰几何与呈现状态。
    void SetThemeTokens(const ThemeTokens& tokens, bool animate);
    const ThemeTokens& theme_tokens() const { return theme_tokens_; }

    // 同步设置玻璃形状与窗口矩形，只触发一次区域重建与绘制
    void SetGlassFrameInset(float inset_dip,
                            float radius_dip,
                            int x,
                            int y,
                            int width,
                            int height) {
        glass_frame_.valid = true;
        glass_frame_.inset = true;
        glass_frame_.inset_dip = inset_dip;
        glass_frame_.radius_dip = radius_dip;
        SetBounds(x, y, width, height);
    }
    void RefreshGlassRegion();

    RECT final_rect() const { return final_rect_; }

    HWND hwnd() const { return hwnd_; }
    // 绘制与命中测试共用的有效 DPI：原点呈现期间随缩放变化
    unsigned dpi() const { return effective_dpi_; }

protected:
    virtual bool HitTest(POINT client) const = 0;
    virtual bool IsInteractive(POINT client) const { return HitTest(client); }
    // 命中但当前不可执行（例如不可切歌）时使用禁用光标，与可点击态区分
    virtual bool IsBlocked(POINT) const { return false; }
    // 光标策略钩子：返回 true 时使用 cursor 指定的系统光标，跳过默认的命中/禁用/可交互判定；
    // 拖出会话等模态手势用它把光标固定为普通箭头
    virtual bool OverrideCursor(POINT, LPCWSTR&) const { return false; }
    // 模态绘制闸门：返回 true 时 Render 只登记待补绘而不执行，
    // 供 OLE 拖出等模态循环期间禁止重入同步绘制，手势结束后由 Refresh 统一补绘
    virtual bool DefersRender() const { return false; }
    // 表面容量预算：动画期间尺寸持续变化的目标窗口把它一次分配到动画包络，
    // 避免尺寸逐帧增长触发合成表面重建；默认按当前所需尺寸分配。
    virtual void DesiredSurfaceCapacity(int required_width,
                                        int required_height,
                                        int* capacity_width,
                                        int* capacity_height) const {
        *capacity_width = required_width;
        *capacity_height = required_height;
    }
    // 合成后端：返回 true 的窗口把整窗内容托管给 Windows.UI.Composition，
    // 后续阶段在同一根容器下挂条带视觉与视口遮罩，滚动不再依赖应用帧。
    // 能力不可用时该窗口整体回退到 IDComposition 路径，功能与视觉不降级。
    virtual bool UsesCompositorSurface() const { return false; }
    // 基面绘制提交后、合成布局同步前的钩子：需要独立子表面的窗口在此绘制子层
    virtual HRESULT DrawCompositorLayers(Painter&) { return S_OK; }
    // 合成器后端句柄：供子层（如条带轮播）查询能力与绘制，未启用时为空
    CompositorSurface* compositor_surface() const { return compositor_surface_.get(); }
    virtual void Draw(Painter& painter, float width_dip, float height_dip) = 0;
    virtual void OnClick(POINT) {}
    virtual void OnRightClick(POINT) {}
    virtual void OnMiddleClick(POINT) {}
    virtual void OnLeftButtonDown(POINT) {}
    virtual bool OnLeftButtonUp(POINT) { return false; }
    virtual void OnLeftButtonDoubleClick(POINT) {}
    virtual void OnRightButtonDown(POINT) {}
    virtual bool OnRightButtonUp(POINT) { return false; }
    virtual void OnMouseMove(POINT) {}
    virtual void OnMouseLeave() {}
    virtual void OnMouseWheel(POINT, int) {}
    virtual void OnCaptureChanged() {}
    virtual void OnDpiChanged(unsigned) {}
    virtual void OnDisplayChange() {}
    virtual void OnTimer(UINT) {}
    virtual void OnSettingChange() {}
    virtual bool OnMessage(UINT, WPARAM, LPARAM, LRESULT&) { return false; }

    // 帧时钟：运行期间按合成器节拍推进动画，至少还有一个动画未静止时保持运行。
    // OnFrame 返回 true 表示仍需继续推进。
    void StartFrames();
    void StopFrames();
    bool frames_running() const { return frames_running_; }
    // 复位一次性鼠标离开跟踪：几何变化或系统漏发 WM_MOUSELEAVE 后，
    // 下一次 WM_MOUSEMOVE 会重新注册，避免悬停状态永久停留
    void ResetMouseTracking() { tracking_mouse_ = false; }
    // 滑动式呈现不经过 Reveal 状态机，展示后仍需标记为已呈现：
    // 命中测试与输入守卫以 presence 判定当前窗口是否可交互
    void MarkShown() { presence_ = Presence::Shown; }
    virtual bool OnFrame(float) { return false; }
    // 令牌采样落地后的回调：窗口可在此同步窗口之外的内容（例如缩略图宿主底色）。
    virtual void OnThemeApplied(const ThemeTokens&) {}
    // 推进主题过渡；返回 true 表示过渡仍在进行。
    bool StepThemeTransition(double now);
    // 呈现帧回调：缩放或不透明度变化时同步窗口之外的内容，例如 DWM 缩略图
    virtual void OnRevealFrame(float, float) {}
    // 退场动画结束且窗口已隐藏，用于释放只在呈现期间存在的外部内容
    virtual void OnRevealEnded() {}
    float reveal_alpha() const { return reveal_alpha_; }
    // 浮层定位到目标显示器时同步真实 DPI，呈现过程中有效 DPI 由呈现帧计算
    void SetMonitorDpi(unsigned dpi) {
        dpi_ = dpi;
        if (presence_ != Presence::Appearing && presence_ != Presence::Leaving) {
            effective_dpi_ = dpi;
        }
    }

    Graphics& graphics_;
    HWND hwnd_{nullptr};
    unsigned dpi_{96};
private:
    friend void RegisterCompositedWindow(CompositedWindow* window);
    friend void UnregisterCompositedWindow(CompositedWindow* window);
    friend void NotifyDeviceLost(Graphics& graphics, CompositedWindow* initiator);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);
    bool EnsureTarget();
    bool EnsureSurface(int required_width, int required_height);
    // 创建合成器后端；仅真实能力失败后该窗口不再重试并整体走 IDComposition 路径，
    // 图形设备暂时未就绪时延后到设备恢复后重试
    bool EnsureCompositorSurface();
    HRESULT BeginSurfaceDraw(Microsoft::WRL::ComPtr<ID2D1DeviceContext>* context, POINT* offset);
    HRESULT EndSurfaceDraw();
    void ComputeRenderExtent(int* width, int* height) const;
    void ApplyPendingBounds();
    void Render();
    // 只释放设备相关组合资源与绘制器，严禁触碰呈现/滑动/区域状态
    void ReleaseDeviceResources();
    void ScheduleDeviceRetry(unsigned delay_ms);
    void OnDeviceRestored();
    // 非设备丢失类绘制失败：整体丢弃设备相关资源并退避重建，避免逐帧重复同一失败
    void HandleDrawFailure(HRESULT hr, const char* stage);
    void BeginReveal(POINT anchor_screen,
                     float start_scale,
                     float duration_seconds,
                     bool scale_content);
    bool StepReveal();
    void ApplyRevealBounds();
    bool StepSlide();
    void ApplySlide();
    void AdvanceFrame();
    bool ApplyRegionBlur();
    void DisableRegionBlur();
    void ApplyThemeSample(double now);

    static constexpr UINT kFrameTimerId = 0x7FA0;
    static constexpr UINT kDeviceRetryTimerId = 0x7FA1;

    enum class Slide { Rest, Entering, Leaving };

    struct GlassFrame {
        bool valid{false};
        bool inset{false};
        RectF rect{};
        float inset_dip{0.0f};
        float radius_dip{0.0f};
    };

    std::wstring class_name_;
    Microsoft::WRL::ComPtr<IDCompositionTarget> target_;
    Microsoft::WRL::ComPtr<IDCompositionVisual> visual_;
    Microsoft::WRL::ComPtr<IDCompositionSurface> surface_;
    // 合成器后端：非空表示该窗口的整窗内容由 Windows.UI.Composition 承载
    std::unique_ptr<CompositorSurface> compositor_surface_;
    // 后端创建失败后置位：只回退一次，不逐帧重试
    bool compositor_failed_{false};
    // 绘制器缓存归属图形设备代际，表面容量变化与渲染目标变化不失效
    std::unique_ptr<Painter> painter_;
    std::uint64_t device_generation_{0};
    int surface_width_{0};
    int surface_height_{0};
    GlassFrame glass_frame_;
    // 圆角窗口区域状态：区域尺寸变化后需要重新提交
    bool region_applied_{false};
    int region_left_{0};
    int region_top_{0};
    int region_right_{0};
    int region_bottom_{0};
    int region_diameter_{0};
    // 背板模糊状态：区域变化后必须重挂，隐藏与销毁时必须摘除。
    bool glass_blur_{false};
    bool blur_applied_{false};
    bool blur_warned_{false};
    ThemeTokens theme_tokens_{};
    ThemeTransition theme_transition_{};
    Presence presence_{Presence::Hidden};
    RECT final_rect_{};
    // 帧循环内的尺寸变化先完成新尺寸内容绘制，再在 Render 提交前统一写入窗口
    RECT pending_rect_{};
    bool bounds_pending_{false};
    bool applying_bounds_{false};
    POINT reveal_anchor_{};
    double reveal_started_{0.0};
    // 本次入场时长；内容型浮层可用更短的纯淡入，与面板生长动画解耦
    float reveal_duration_{motion::timing::kRevealInSeconds};
    // true 为缩放生长呈现；false 为纯淡入呈现，几何全程固定完整尺寸
    bool reveal_scale_{true};
    float reveal_from_{1.0f};
    float reveal_alpha_from_{1.0f};
    float reveal_progress_{1.0f};
    float reveal_alpha_{1.0f};
    float render_alpha_{1.0f};
    unsigned effective_dpi_{96};
    bool reveal_stepping_{false};
    Slide slide_{Slide::Rest};
    int slide_hide_offset_{0};
    // 本次滑动的时长：由调用方指定，入场与联动退场据此对齐
    float slide_duration_{motion::timing::kSlideInSeconds};
    float slide_from_{1.0f};
    float slide_offset_{0.0f};
    double slide_started_{0.0};
    double frame_last_{0.0};
    bool frames_running_{false};
    bool timer_frames_{false};
    // 帧循环期间的脏标记：同一帧内的多次刷新与尺寸变化合并成一次整面绘制
    bool render_pending_{false};
    bool tracking_mouse_{false};
    // 绘制失败节流：同一错误码只在首次与长间隔时记录，避免失败循环刷爆日志
    HRESULT last_failure_hr_{S_OK};
    unsigned failure_count_{0};
};

// 设备恢复协调：窗口构造/析构自注册；任一窗口检测到设备丢失时，
// 先让全部窗口卸下组合资源，再单点重建图形设备，最后广播各窗口自愈。
void RegisterCompositedWindow(CompositedWindow* window);
void UnregisterCompositedWindow(CompositedWindow* window);
void NotifyDeviceLost(Graphics& graphics, CompositedWindow* initiator);

}  // namespace gw

#pragma once

#include "ui/core/geometry.h"
#include "ui/core/graphics.h"
#include "ui/core/image.h"
#include "ui/core/theme.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include <d2d1.h>
#include <d2d1_1.h>
#include <windows.h>
#include <wrl/client.h>

namespace gw {

// 帧绑定的绘制器：窗口级持久对象，画刷、文本布局、位图与几何按渲染目标身份缓存。
// 所有颜色来自语义色板，绘制层不持有品牌色以外的硬编码颜色。
class Painter {
public:
    explicit Painter(Graphics& graphics);

    bool BeginFrame(ID2D1RenderTarget* target, std::uint64_t surface_epoch);
    void SetOffset(float x, float y);

    void FillRounded(const RectF& rect, float radius, const D2D1_COLOR_F& color);
    void StrokeRounded(const RectF& rect,
                       float radius,
                       const D2D1_COLOR_F& color,
                       float stroke_width = 1.0f);
    void FillRect(const RectF& rect, const D2D1_COLOR_F& color);
    void FillEllipse(float center_x, float center_y, float radius_x, float radius_y,
                     const D2D1_COLOR_F& color);
    void FillTriangle(float x1, float y1, float x2, float y2, float x3, float y3,
                      const D2D1_COLOR_F& color);
    void DrawLine(float x1, float y1, float x2, float y2,
                  const D2D1_COLOR_F& color, float stroke_width = 1.0f);
    void DrawRoundedHairline(const RectF& rect, float radius,
                             const D2D1_COLOR_F& color, float stroke_width = 1.0f);

    void DrawText(const std::wstring& text,
                  TextStyle style,
                  const D2D1_COLOR_F& color,
                  const RectF& rect,
                  DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT paragraph = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                  bool ellipsis = false);

    // 位图按 ImageData 永久身份缓存；圆角裁剪仅在非嵌套场景使用。
    bool DrawImage(const ImageRef& image, const RectF& rect, float opacity = 1.0f,
                   float radius = 0.0f);

    // 纯文本宽度：滚动字幕按此判断是否需要轮播。
    float MeasureText(const std::wstring& text, TextStyle style);

    // 轴对齐裁剪：滚动字幕逐帧只改变文字位置，用最轻的裁剪入口
    bool PushAxisClip(const RectF& rect);
    void PopAxisClip();

    // 品牌徽记按矢量绘制：翅脉镂空属于大尺寸细节，浮层内一律使用紧凑形态。
    void DrawBrandMark(float x, float y, float size, float opacity = 1.0f);

    // 品牌徽记的振翅形态：energy 为正时展翅上抬，为负时收翅下沉。
    // 与任务栏的 LogoMotion 配合，悬浮、按压与点击由同一能量驱动。
    void DrawLogo(float x, float y, float size, float opacity = 1.0f, float energy = 0.0f);

    ID2D1Layer* EnsureFadeLayer(float width_dip, float height_dip);
    ID2D1RenderTarget* target() const { return target_; }

    // 内容整体不透明度：灵动岛形变时对两种呈现做交叉淡入，不逐元素改色。
    // 同一时刻只允许一个不透明度层；圆角裁剪层可以按调用顺序嵌套。
    bool PushOpacity(const RectF& bounds, float opacity);
    void PopOpacity();

    // 圆角几何裁剪：按调用顺序成对使用，允许一层以上嵌套（例如列表内再裁圆角图片）。
    bool PushRoundedClip(const RectF& rect, float radius);
    void PopRoundedClip();

private:
    struct ColorKey {
        std::array<std::uint32_t, 4> bits{};
        bool operator<(const ColorKey& other) const { return bits < other.bits; }
    };

    void ClearCaches();
    ID2D1SolidColorBrush* Brush(const D2D1_COLOR_F& color);
    ID2D1Bitmap* BitmapFor(const ImageRef& image);
    IDWriteTextLayout* LayoutFor(const std::wstring& text,
                                 TextStyle style,
                                 float width,
                                 float height,
                                 DWRITE_TEXT_ALIGNMENT alignment,
                                 DWRITE_PARAGRAPH_ALIGNMENT paragraph,
                                 bool ellipsis);
    IDWriteInlineObject* EllipsisSign();
    bool EnsureClipLayer(int depth);
    bool EnsureBrandGeometry();
    bool EnsureBrandBrush();
    bool EnsureLogo();

    Graphics& graphics_;
    ID2D1RenderTarget* target_{nullptr};
    // 设备上下文用于高质量位图缩放；目标不是设备上下文时退化为线性插值
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> context_;
    std::uint64_t surface_epoch_{0};
    bool bound_{false};

    std::map<ColorKey, Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>> brushes_;
    std::unordered_map<std::uint64_t, Microsoft::WRL::ComPtr<ID2D1Bitmap>> images_;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<IDWriteTextLayout>> layouts_;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis_;
    bool ellipsis_attempted_{false};
    Microsoft::WRL::ComPtr<ID2D1Layer> fade_layer_;
    float fade_width_{0.0f};
    float fade_height_{0.0f};
    // 圆角裁剪层按深度缓存：嵌套裁剪各自持有独立层资源，弹出后可复用
    std::vector<Microsoft::WRL::ComPtr<ID2D1Layer>> clip_layers_;
    int clip_depth_{0};
    Microsoft::WRL::ComPtr<ID2D1Layer> opacity_layer_;
    float opacity_width_{0.0f};
    float opacity_height_{0.0f};
    bool opacity_active_{false};
    int axis_clip_depth_{0};
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> brand_geometry_;
    bool brand_attempted_{false};
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> brand_stops_;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brand_brush_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> logo_;
    bool logo_attempted_{false};
    float offset_x_{0.0f};
    float offset_y_{0.0f};
};

}  // namespace gw

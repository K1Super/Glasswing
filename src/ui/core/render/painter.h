#pragma once

#include "ui/core/geometry/geometry.h"
#include "ui/core/render/graphics.h"
#include "ui/core/render/painter_layers.h"
#include "ui/core/render/resource_cache.h"
#include "base/image.h"
#include "ui/core/theme/theme.h"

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

    bool BeginFrame(ID2D1RenderTarget* target, std::uint64_t device_generation);
    // 结束本帧绑定：断言层栈已归零，释放目标与设备上下文引用。
    // 缓存、设备代际与已绑定标记保留，下一帧仍按同一设备资源复用。
    void EndFrame();
    // 子表面绘制（条带等）：前置要求层栈归零且代际匹配；只解绑上下文，不清缓存
    bool BeginSubsurfaceFrame(ID2D1RenderTarget* target, std::uint64_t device_generation);
    void EndSubsurfaceFrame();
    void SetOffset(float x, float y);

    void FillRounded(const RectF& rect, float radius, const D2D1_COLOR_F& color);
    void StrokeRounded(const RectF& rect,
                       float radius,
                       const D2D1_COLOR_F& color,
                       float stroke_width = 1.0f);
    // 玻璃胶囊：lead → 底色（44% 处）→ tail 的三段渐变填充，并用上下渐变高光描出内沿。
    // 高光与染色均透明时退化为平色填充，非玻璃胶囊主题不产生额外绘制。
    void FillGlassChip(const RectF& rect, float radius, const D2D1_COLOR_F& base,
                       const ChipTokens& chip, float alpha = 1.0f);
    void FillGlassEllipse(float center_x, float center_y, float radius_x, float radius_y,
                          const D2D1_COLOR_F& base, const ChipTokens& chip,
                          float alpha = 1.0f);
    // 玻璃内沿柔光：沿外沿内侧绘两层低透明度发光带，模拟内阴影式玻璃边缘。
    void DrawGlassRim(const RectF& rect, float radius, const D2D1_COLOR_F& glow);
    void FillRect(const RectF& rect, const D2D1_COLOR_F& color);
    void FillEllipse(float center_x, float center_y, float radius_x, float radius_y,
                     const D2D1_COLOR_F& color);
    // 纵向渐变胶囊条：中段矩形与上下半圆端帽共用一条纵向色轴，顶部为 head、底部为 foot。
    // 高度收敛到条宽时退化为单枚圆点，此时直接取 foot 色，不给两个物理像素塞入无效渐变
    void FillGradientPin(const RectF& rect, float radius, const D2D1_COLOR_F& head,
                         const D2D1_COLOR_F& foot);
    void FillTriangle(float x1, float y1, float x2, float y2, float x3, float y3,
                      const D2D1_COLOR_F& color);
    void DrawLine(float x1, float y1, float x2, float y2,
                  const D2D1_COLOR_F& color, float stroke_width = 1.0f);
    void DrawRoundedHairline(const RectF& rect, float radius,
                             const D2D1_COLOR_F& color, float stroke_width = 1.0f);
    // 静态颗粒：64×64 瓦片平铺，覆盖圆角区域；同色只生成一次位图。
    void FillGrain(const RectF& rect, float radius, const D2D1_COLOR_F& color,
                   float alpha);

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
    // 垂直镜像：浮影主题在图标下方绘制低透明度倒影，不复制、不拉伸源图。
    bool DrawImageMirrored(const ImageRef& image, const RectF& rect, float opacity = 1.0f);

    // 纯文本宽度：滚动字幕按此判断是否需要轮播。
    float MeasureText(const std::wstring& text, TextStyle style);

    // 轴对齐裁剪：单行文字或图标带越界时用最轻的裁剪入口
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

    // 单行滚动文字的视口淡出层：两端 alpha 线性归零、中间保持实心，
    // 与合成器条带遮罩使用同一组停靠点。静态回落与条带切换时
    // 位置和透明度完全一致，不会出现二值裁切线。
    bool PushHorizontalFade(const RectF& bounds, float fade_left, float fade_right);
    void PopHorizontalFade();

    // 圆角几何裁剪：按调用顺序成对使用，允许一层以上嵌套（例如列表内再裁圆角图片）。
    bool PushRoundedClip(const RectF& rect, float radius);
    void PopRoundedClip();

private:
    // 布局用途是缓存键的一部分：Measure 使用独立实例与固定 4096×64，不被绘制改写
    enum class LayoutUsage { Draw, Measure };
    struct LayoutKey {
        std::wstring text;
        TextStyle style{TextStyle::Body};
        int width{0};
        int height{0};
        int alignment{0};
        int paragraph{0};
        bool ellipsis{false};
        LayoutUsage usage{LayoutUsage::Draw};
        bool operator==(const LayoutKey& other) const {
            return text == other.text && style == other.style && width == other.width &&
                   height == other.height && alignment == other.alignment &&
                   paragraph == other.paragraph && ellipsis == other.ellipsis &&
                   usage == other.usage;
        }
    };
    struct LayoutKeyHash {
        std::size_t operator()(const LayoutKey& key) const;
    };

    struct ColorKey {
        std::array<std::uint32_t, 4> bits{};
        bool operator<(const ColorKey& other) const { return bits < other.bits; }
    };
    struct ChipFillKey {
        std::array<std::uint32_t, 12> bits{};
        bool operator<(const ChipFillKey& other) const { return bits < other.bits; }
    };
    struct ChipRimKey {
        std::array<std::uint32_t, 8> bits{};
        bool operator<(const ChipRimKey& other) const { return bits < other.bits; }
    };
    struct PinGradientKey {
        std::array<std::uint32_t, 8> bits{};
        bool operator<(const PinGradientKey& other) const { return bits < other.bits; }
    };
    struct GradientBrushEntry {
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stops;
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brush;
        std::uint64_t used{0};
    };

    void ClearCaches();
    ID2D1SolidColorBrush* Brush(const D2D1_COLOR_F& color);
    ID2D1LinearGradientBrush* ChipFillBrush(const D2D1_COLOR_F& lead,
                                            const D2D1_COLOR_F& base,
                                            const D2D1_COLOR_F& tail);
    ID2D1LinearGradientBrush* ChipRimBrush(const D2D1_COLOR_F& top,
                                           const D2D1_COLOR_F& bottom);
    ID2D1LinearGradientBrush* PinGradientBrush(const D2D1_COLOR_F& head,
                                               const D2D1_COLOR_F& foot);
    bool EnsureGrain(const D2D1_COLOR_F& color);
    ID2D1Bitmap* BitmapFor(const ImageRef& image);
    IDWriteTextLayout* LayoutFor(const std::wstring& text,
                                 TextStyle style,
                                 float width,
                                 float height,
                                 DWRITE_TEXT_ALIGNMENT alignment,
                                 DWRITE_PARAGRAPH_ALIGNMENT paragraph,
                                 bool ellipsis,
                                 LayoutUsage usage);
    IDWriteInlineObject* EllipsisSign(TextStyle style);
    bool EnsureClipLayer(int depth);
    // 圆角裁剪几何按矩形缓存：滑动与静止期间图标矩形不变，
    // 每帧重建几何会让每帧产生数十次几何分配
    ID2D1RoundedRectangleGeometry* RoundedGeometryFor(const RectF& rect, float radius);
    bool EnsureBrandGeometry();
    bool EnsureBrandBrush();
    bool EnsureLogo();

    Graphics& graphics_;
    ID2D1RenderTarget* target_{nullptr};
    // 设备上下文用于高质量位图缩放；目标不是设备上下文时退化为线性插值
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> context_;
    std::uint64_t device_generation_{0};
    bool bound_{false};

    struct BrushEntry {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
        std::uint64_t used{0};
    };
    std::map<ColorKey, BrushEntry> brushes_;
    // 玻璃胶囊渐变画刷按三段/两段颜色缓存：静态选中态复用，过渡态随透明度自然重建
    std::map<ChipFillKey, GradientBrushEntry> chip_fill_brushes_;
    std::map<ChipRimKey, GradientBrushEntry> chip_rim_brushes_;
    // 频谱条渐变按两条端点色缓存：条高逐帧变化只移动色轴，不重建画刷
    std::map<PinGradientKey, GradientBrushEntry> pin_gradient_brushes_;
    // 位图与文本布局按最近使用淘汰：容量触顶时只释放最久未用的少量条目，
    // 不再整体清空后逐帧重建。
    struct BitmapEntry {
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
        std::uint64_t used{0};
    };
    std::unordered_map<std::uint64_t, BitmapEntry> images_;
    // 文本布局按用途 + 尺寸 + 样式 + 对齐 + 截断全维度索引，分桶 LRU 淘汰
    ResourceCache<LayoutKey, Microsoft::WRL::ComPtr<IDWriteTextLayout>, LayoutKeyHash> layouts_{
        static_cast<std::size_t>(128)};
    // 单调使用计数：所有缓存共用一条时间线，命中即刷新，淘汰只看相对新旧
    std::uint64_t use_clock_{0};
    // 省略号裁剪签名按文本样式缓存：省略号字形取自对应样式的文本格式，
    // 空格式必然创建失败；失败按样式记录，不影响其它样式
    std::array<Microsoft::WRL::ComPtr<IDWriteInlineObject>,
               static_cast<size_t>(TextStyle::Count)>
        ellipsis_signs_;
    std::array<bool, static_cast<size_t>(TextStyle::Count)> ellipsis_attempted_{};
    Microsoft::WRL::ComPtr<ID2D1Layer> fade_layer_;
    float fade_width_{0.0f};
    float fade_height_{0.0f};
    // 滚动文字专用淡出层：与整窗呈现的 fade_layer_ 分开持有，
    // 避免在同一时刻被两层语义复用
    Microsoft::WRL::ComPtr<ID2D1Layer> text_fade_layer_;
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> text_fade_stops_;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> text_fade_brush_;
    float text_fade_width_{0.0f};
    float text_fade_height_{0.0f};
    // 淡出停靠点缓存键：自动收起期间视口宽与羽化宽不变，只重建一次
    float text_fade_stop_width_{0.0f};
    float text_fade_stop_left_{0.0f};
    float text_fade_stop_right_{0.0f};
    bool text_fade_active_{false};
    // 圆角裁剪层按深度缓存：嵌套裁剪各自持有独立层资源，弹出后可复用
    std::vector<Microsoft::WRL::ComPtr<ID2D1Layer>> clip_layers_;
    // 层栈计数与不平衡断言：帧末必须全部归零
    LayerStack layers_;
    struct RoundedGeometryEntry {
        RectF rect;
        float radius{0.0f};
        float offset_x{0.0f};
        float offset_y{0.0f};
        Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> geometry;
        std::uint64_t used{0};
    };
    std::vector<RoundedGeometryEntry> rounded_geometries_;
    Microsoft::WRL::ComPtr<ID2D1Layer> opacity_layer_;
    float opacity_width_{0.0f};
    float opacity_height_{0.0f};
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> brand_geometry_;
    bool brand_attempted_{false};
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> brand_stops_;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brand_brush_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> logo_;
    bool logo_attempted_{false};
    // 颗粒瓦片与画刷按颜色键复用：主题切换只重建一次，不参与逐帧生成。
    Microsoft::WRL::ComPtr<ID2D1Bitmap> grain_bitmap_;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush> grain_brush_;
    std::array<std::uint32_t, 4> grain_key_{};
    bool grain_valid_{false};
    float offset_x_{0.0f};
    float offset_y_{0.0f};
};

}  // namespace gw

#include "ui/core/render/painter.h"

#include "base/log.h"
#include "ui/core/render/painter_cache_policy.h"

#include <d2d1helper.h>
#include <shlwapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

namespace gw {
namespace {

constexpr size_t kMaxBrushes = 256;
constexpr size_t kMaxImages = 64;
constexpr size_t kMaxChipBrushes = 32;

// 最近使用淘汰：容量触顶时保留最新的约 7/8 条目，其余按使用时间从旧到新释放。
// 相比整体清空，命中率不会在每次触顶时归零，也不会在同一帧重建全部资源。
template <typename Cache>
void TrimCache(Cache& cache, size_t capacity) {
    if (cache.size() <= capacity) {
        return;
    }
    std::vector<std::uint64_t> stamps;
    stamps.reserve(cache.size());
    for (const auto& item : cache) {
        stamps.push_back(item.second.used);
    }
    std::sort(stamps.begin(), stamps.end());
    const size_t keep = std::max<size_t>(1, capacity - capacity / 8);
    const std::uint64_t threshold = stamps[stamps.size() - keep];
    for (auto it = cache.begin(); it != cache.end();) {
        if (it->second.used < threshold) {
            it = cache.erase(it);
        } else {
            ++it;
        }
    }
}

// 徽记 PNG 的内嵌资源标识与振翅切分参数，与 G1 的徽记动效保持一致。
constexpr int kLogoPngResourceId = 201;
constexpr float kLogoBodyHalf = 0.028f;
constexpr float kLogoWingSplit = 0.52f;
constexpr float kLogoUpperSpread = 0.045f;
constexpr float kLogoUpperRise = 0.02f;
constexpr float kLogoLowerSpread = 0.012f;
constexpr float kLogoLift = 0.04f;

D2D1_RECT_F ToD2D(const RectF& rect, float ox, float oy) {
    return D2D1::RectF(rect.left + ox, rect.top + oy, rect.right + ox, rect.bottom + oy);
}

D2D1_COLOR_F Rgba(float r, float g, float b, float a = 1.0f) {
    return D2D1::ColorF(r, g, b, a);
}

D2D1_COLOR_F ScaleColorAlpha(const D2D1_COLOR_F& color, float factor) {
    return D2D1::ColorF(color.r, color.g, color.b,
                        std::clamp(color.a * factor, 0.0f, 1.0f));
}

bool ChipHasDecor(const ChipTokens& chip) {
    return chip.lead.a > 0.0005f || chip.tail.a > 0.0005f ||
           chip.rim_top.a > 0.0005f || chip.rim_bottom.a > 0.0005f;
}

// 145° 线性渐变：渐变线过中心指向屏幕坐标的右下偏下，
// 长度取盒体在方向上的投影，使三段色带在角落处的落点与设计稿一致。
void SetCssGradientPoints(ID2D1LinearGradientBrush* brush, const RectF& bounds) {
    constexpr float kRadians = 145.0f * 3.14159265358979f / 180.0f;
    const float dx = std::sin(kRadians);
    const float dy = -std::cos(kRadians);
    const float length = std::abs(bounds.width() * dx) + std::abs(bounds.height() * dy);
    const float center_x = (bounds.left + bounds.right) * 0.5f;
    const float center_y = (bounds.top + bounds.bottom) * 0.5f;
    brush->SetStartPoint(
        D2D1::Point2F(center_x - dx * length * 0.5f, center_y - dy * length * 0.5f));
    brush->SetEndPoint(
        D2D1::Point2F(center_x + dx * length * 0.5f, center_y + dy * length * 0.5f));
}

void AddMirroredWing(ID2D1GeometrySink* sink, bool upper, bool mirrored) {
    const float mirror = mirrored ? -1.0f : 1.0f;
    const float shift = mirrored ? 128.0f : 0.0f;
    auto point = [&](float x, float y) {
        return D2D1::Point2F(shift + mirror * x, y);
    };
    if (upper) {
        sink->BeginFigure(point(61.0f, 45.0f), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddBezier(D2D1::BezierSegment(point(46.0f, 34.0f), point(28.0f, 20.0f),
                                            point(11.0f, 11.0f)));
        sink->AddBezier(D2D1::BezierSegment(point(8.5f, 9.5f), point(6.5f, 12.0f),
                                            point(7.5f, 15.0f)));
        sink->AddBezier(D2D1::BezierSegment(point(10.5f, 26.0f), point(15.0f, 38.0f),
                                            point(22.0f, 48.0f)));
        sink->AddBezier(D2D1::BezierSegment(point(30.0f, 57.0f), point(43.0f, 61.0f),
                                            point(53.0f, 58.0f)));
        sink->AddBezier(D2D1::BezierSegment(point(57.5f, 56.5f), point(59.5f, 51.0f),
                                            point(60.0f, 45.0f)));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        return;
    }
    sink->BeginFigure(point(59.0f, 61.0f), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddBezier(D2D1::BezierSegment(point(48.0f, 60.5f), point(37.0f, 65.0f),
                                        point(30.0f, 72.0f)));
    sink->AddBezier(D2D1::BezierSegment(point(23.0f, 79.0f), point(21.0f, 90.0f),
                                        point(27.0f, 99.0f)));
    sink->AddBezier(D2D1::BezierSegment(point(33.0f, 107.0f), point(45.0f, 107.0f),
                                        point(53.0f, 100.0f)));
    sink->AddBezier(D2D1::BezierSegment(point(58.0f, 94.0f), point(60.0f, 86.0f),
                                        point(60.0f, 78.0f)));
    sink->AddBezier(D2D1::BezierSegment(point(60.3f, 72.0f), point(60.2f, 66.0f),
                                        point(59.0f, 61.0f)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

void AddBody(ID2D1GeometrySink* sink) {
    sink->BeginFigure(D2D1::Point2F(60.4f, 40.0f), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(60.4f, 35.0f), D2D1::Point2F(61.8f, 32.0f), D2D1::Point2F(64.0f, 32.0f)));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(66.2f, 32.0f), D2D1::Point2F(67.6f, 35.0f), D2D1::Point2F(67.6f, 40.0f)));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(67.6f, 52.0f), D2D1::Point2F(66.4f, 76.0f), D2D1::Point2F(64.0f, 96.0f)));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(61.6f, 76.0f), D2D1::Point2F(60.4f, 52.0f), D2D1::Point2F(60.4f, 40.0f)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

}  // namespace

Painter::Painter(Graphics& graphics) : graphics_(graphics) {
    static_assert(sizeof(D2D1_COLOR_F) == sizeof(std::array<std::uint32_t, 4>),
                  "颜色键依赖 D2D1_COLOR_F 的紧凑布局");
}

bool Painter::BeginFrame(ID2D1RenderTarget* target, std::uint64_t device_generation) {
    if (target == nullptr) {
        return false;
    }
    // 同一图形设备创建的设备资源可跨 BeginDraw 返回的渲染目标复用：
    // 渲染目标指针每帧变化不构成缓存失效，只有首次绑定或设备代际变化才清空。
    if (PainterCacheRequiresReset(bound_, device_generation_, device_generation)) {
        ClearCaches();
        device_generation_ = device_generation;
    }
    // 层栈由 EndFrame 断言并复位；BeginFrame 不再静默清零，遗留不平衡必须可观测
    if (!layers_.Balanced()) {
        Log::Error("BeginFrame 检测到上一帧层栈未平衡，已按帧末复位状态继续");
    }
    target_ = target;
    bound_ = true;
    context_.Reset();
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> context;
    if (SUCCEEDED(target_->QueryInterface(IID_PPV_ARGS(&context)))) {
        context_ = context;
    }
    offset_x_ = 0.0f;
    offset_y_ = 0.0f;
    target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

void Painter::EndFrame() {
    // 帧末断言：圆角裁剪、轴对齐裁剪与不透明度层必须成对归零。
    // 释放目标后再弹层属于未定义行为，因此这里只记录并复位计数，由调用方修复配对。
    if (!layers_.Balanced()) {
        Log::Error("绘制层栈不平衡 rounded=" + std::to_string(layers_.rounded_depth()) +
                   " axis=" + std::to_string(layers_.axis_depth()) +
                   " opacity=" + (layers_.opacity_active() ? "1" : "0"));
    }
    if (text_fade_active_) {
        Log::Error("EndFrame 检测到文字淡出层未弹出，已强制弹出");
        if (target_ != nullptr) {
            target_->PopLayer();
        }
        text_fade_active_ = false;
    }
    layers_.Reset();
    // 只解绑本帧目标，不清 bound_/设备代际/缓存：同一设备资源可跨目标复用，
    // 清 bound_ 会让下一帧误判为首次绑定并整表重建
    target_ = nullptr;
    context_.Reset();
    offset_x_ = 0.0f;
    offset_y_ = 0.0f;
}

bool Painter::BeginSubsurfaceFrame(ID2D1RenderTarget* target,
                                   std::uint64_t device_generation) {
    if (target == nullptr || !bound_) {
        return false;
    }
    if (!SubsurfaceFrameAllowed(layers_.rounded_depth(), layers_.axis_depth(),
                                layers_.opacity_active(), device_generation_,
                                device_generation)) {
        Log::Error("子表面绘制前置条件不满足 rounded=" +
                   std::to_string(layers_.rounded_depth()) +
                   " axis=" + std::to_string(layers_.axis_depth()) +
                   " opacity=" + (layers_.opacity_active() ? "1" : "0"));
        return false;
    }
    // 只切换绘制目标，保留全部缓存与设备代际；子层绘制不得看到基面的裁剪状态
    target_ = target;
    context_.Reset();
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> context;
    if (SUCCEEDED(target_->QueryInterface(IID_PPV_ARGS(&context)))) {
        context_ = context;
    }
    offset_x_ = 0.0f;
    offset_y_ = 0.0f;
    target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

void Painter::EndSubsurfaceFrame() {
    if (!layers_.Balanced()) {
        Log::Error("子表面绘制结束时层栈不平衡 rounded=" +
                   std::to_string(layers_.rounded_depth()) +
                   " axis=" + std::to_string(layers_.axis_depth()));
        layers_.Reset();
    }
    // 只解绑上下文，不清缓存：条带等子表面下一帧仍复用同一批资源
    target_ = nullptr;
    context_.Reset();
    offset_x_ = 0.0f;
    offset_y_ = 0.0f;
}

void Painter::ClearCaches() {
    brushes_.clear();
    chip_fill_brushes_.clear();
    chip_rim_brushes_.clear();
    pin_gradient_brushes_.clear();
    layouts_.Clear();
    images_.clear();
    use_clock_ = 0;
    fade_layer_.Reset();
    fade_width_ = 0.0f;
    fade_height_ = 0.0f;
    text_fade_layer_.Reset();
    text_fade_stops_.Reset();
    text_fade_brush_.Reset();
    text_fade_width_ = 0.0f;
    text_fade_height_ = 0.0f;
    text_fade_stop_width_ = 0.0f;
    text_fade_stop_left_ = 0.0f;
    text_fade_stop_right_ = 0.0f;
    text_fade_active_ = false;
    clip_layers_.clear();
    layers_.Reset();
    rounded_geometries_.clear();
    opacity_layer_.Reset();
    opacity_width_ = 0.0f;
    opacity_height_ = 0.0f;
    brand_geometry_.Reset();
    brand_attempted_ = false;
    brand_stops_.Reset();
    brand_brush_.Reset();
    logo_.Reset();
    logo_attempted_ = false;
    grain_bitmap_.Reset();
    grain_brush_.Reset();
    grain_key_ = {};
    grain_valid_ = false;
}

void Painter::SetOffset(float x, float y) {
    offset_x_ = x;
    offset_y_ = y;
}

ID2D1SolidColorBrush* Painter::Brush(const D2D1_COLOR_F& color) {
    if (target_ == nullptr) {
        return nullptr;
    }
    ColorKey key;
    std::memcpy(key.bits.data(), &color, sizeof(color));
    const auto found = brushes_.find(key);
    if (found != brushes_.end()) {
        found->second.used = ++use_clock_;
        return found->second.brush.Get();
    }
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(target_->CreateSolidColorBrush(color, &brush)) || !brush) {
        return nullptr;
    }
    BrushEntry entry;
    entry.brush = std::move(brush);
    entry.used = ++use_clock_;
    auto inserted = brushes_.emplace(key, std::move(entry));
    // 动态主题会在过渡期间产生更多颜色：按最近使用淘汰，而不是整体清空。
    TrimCache(brushes_, kMaxBrushes);
    return inserted.first->second.brush.Get();
}

void Painter::FillRounded(const RectF& rect, float radius, const D2D1_COLOR_F& color) {
    ID2D1SolidColorBrush* brush = Brush(color);
    if (brush == nullptr) {
        return;
    }
    target_->FillRoundedRectangle(
        D2D1::RoundedRect(ToD2D(rect, offset_x_, offset_y_), radius, radius), brush);
}

void Painter::StrokeRounded(const RectF& rect, float radius, const D2D1_COLOR_F& color,
                            float stroke_width) {
    ID2D1SolidColorBrush* brush = Brush(color);
    if (brush == nullptr) {
        return;
    }
    target_->DrawRoundedRectangle(
        D2D1::RoundedRect(ToD2D(rect, offset_x_, offset_y_), radius, radius), brush,
        stroke_width);
}

void Painter::DrawRoundedHairline(const RectF& rect, float radius, const D2D1_COLOR_F& color,
                                  float stroke_width) {
    // 1px 发丝线落在像素中心，避免高 DPI 下被放大成两像素灰边。
    RectF inset{rect.left + 0.5f, rect.top + 0.5f, rect.right - 0.5f, rect.bottom - 0.5f};
    StrokeRounded(inset, std::max(0.0f, radius - 0.5f), color, stroke_width);
}

void Painter::DrawGlassRim(const RectF& rect, float radius, const D2D1_COLOR_F& glow) {
    if (target_ == nullptr || glow.a <= 0.0005f) {
        return;
    }
    // 贴近外沿的高亮带 + 更靠内的一圈柔光带，模拟内阴影式玻璃边缘的渐弱过渡。
    const float near_inset = 1.25f;
    StrokeRounded({rect.left + near_inset, rect.top + near_inset, rect.right - near_inset,
                   rect.bottom - near_inset},
                  std::max(0.0f, radius - near_inset), glow, 1.5f);
    const float soft_inset = 2.5f;
    StrokeRounded({rect.left + soft_inset, rect.top + soft_inset, rect.right - soft_inset,
                   rect.bottom - soft_inset},
                  std::max(0.0f, radius - soft_inset), ScaleColorAlpha(glow, 0.35f), 3.0f);
}

ID2D1LinearGradientBrush* Painter::ChipFillBrush(const D2D1_COLOR_F& lead,
                                                const D2D1_COLOR_F& base,
                                                const D2D1_COLOR_F& tail) {
    if (target_ == nullptr) {
        return nullptr;
    }
    ChipFillKey key;
    const std::array<D2D1_COLOR_F, 3> colors{lead, base, tail};
    std::memcpy(key.bits.data(), colors.data(), sizeof(colors));
    const auto found = chip_fill_brushes_.find(key);
    if (found != chip_fill_brushes_.end()) {
        found->second.used = ++use_clock_;
        return found->second.brush.Get();
    }
    const D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, lead},
        {0.44f, base},
        {1.0f, tail},
    };
    GradientBrushEntry entry;
    if (FAILED(target_->CreateGradientStopCollection(stops, 3, D2D1_GAMMA_1_0,
                                                     D2D1_EXTEND_MODE_CLAMP, &entry.stops)) ||
        !entry.stops) {
        return nullptr;
    }
    if (FAILED(target_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f),
                                                D2D1::Point2F(0.0f, 1.0f)),
            entry.stops.Get(), &entry.brush)) ||
        !entry.brush) {
        return nullptr;
    }
    entry.used = ++use_clock_;
    auto inserted = chip_fill_brushes_.emplace(key, std::move(entry));
    TrimCache(chip_fill_brushes_, kMaxChipBrushes);
    return inserted.first->second.brush.Get();
}

ID2D1LinearGradientBrush* Painter::ChipRimBrush(const D2D1_COLOR_F& top,
                                                const D2D1_COLOR_F& bottom) {
    if (target_ == nullptr) {
        return nullptr;
    }
    ChipRimKey key;
    const std::array<D2D1_COLOR_F, 2> colors{top, bottom};
    std::memcpy(key.bits.data(), colors.data(), sizeof(colors));
    const auto found = chip_rim_brushes_.find(key);
    if (found != chip_rim_brushes_.end()) {
        found->second.used = ++use_clock_;
        return found->second.brush.Get();
    }
    const D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, top},
        {1.0f, bottom},
    };
    GradientBrushEntry entry;
    if (FAILED(target_->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_1_0,
                                                     D2D1_EXTEND_MODE_CLAMP, &entry.stops)) ||
        !entry.stops) {
        return nullptr;
    }
    if (FAILED(target_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f),
                                                D2D1::Point2F(0.0f, 1.0f)),
            entry.stops.Get(), &entry.brush)) ||
        !entry.brush) {
        return nullptr;
    }
    entry.used = ++use_clock_;
    auto inserted = chip_rim_brushes_.emplace(key, std::move(entry));
    TrimCache(chip_rim_brushes_, kMaxChipBrushes);
    return inserted.first->second.brush.Get();
}

ID2D1LinearGradientBrush* Painter::PinGradientBrush(const D2D1_COLOR_F& head,
                                                   const D2D1_COLOR_F& foot) {
    if (target_ == nullptr) {
        return nullptr;
    }
    PinGradientKey key;
    const std::array<D2D1_COLOR_F, 2> colors{head, foot};
    std::memcpy(key.bits.data(), colors.data(), sizeof(colors));
    const auto found = pin_gradient_brushes_.find(key);
    if (found != pin_gradient_brushes_.end()) {
        found->second.used = ++use_clock_;
        return found->second.brush.Get();
    }
    const D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, head},
        {1.0f, foot},
    };
    GradientBrushEntry entry;
    if (FAILED(target_->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_1_0,
                                                     D2D1_EXTEND_MODE_CLAMP, &entry.stops)) ||
        !entry.stops) {
        return nullptr;
    }
    if (FAILED(target_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f),
                                                D2D1::Point2F(0.0f, 1.0f)),
            entry.stops.Get(), &entry.brush)) ||
        !entry.brush) {
        return nullptr;
    }
    entry.used = ++use_clock_;
    auto inserted = pin_gradient_brushes_.emplace(key, std::move(entry));
    TrimCache(pin_gradient_brushes_, kMaxChipBrushes);
    return inserted.first->second.brush.Get();
}

void Painter::FillGradientPin(const RectF& rect, float radius, const D2D1_COLOR_F& head,
                              const D2D1_COLOR_F& foot) {
    if (target_ == nullptr || rect.width() <= 0.0f || rect.height() <= 0.0f) {
        return;
    }
    const float half = rect.width() * 0.5f;
    const float cap = std::clamp(radius, 0.0f, half);
    if (rect.height() <= rect.width() + 0.02f) {
        // 横排点阵待机：直径只有两个物理像素，纵向渐变没有可读空间，直接取基底色
        FillEllipse((rect.left + rect.right) * 0.5f, (rect.top + rect.bottom) * 0.5f, half,
                    rect.height() * 0.5f, foot);
        return;
    }
    ID2D1LinearGradientBrush* brush = PinGradientBrush(head, foot);
    if (brush == nullptr) {
        // 渐变资源失败时以基底色保形退化，形状与位置不变
        FillRect({rect.left, rect.top + cap, rect.right, rect.bottom - cap}, foot);
        FillEllipse((rect.left + rect.right) * 0.5f, rect.top + cap, half, cap, foot);
        FillEllipse((rect.left + rect.right) * 0.5f, rect.bottom - cap, half, cap, foot);
        return;
    }
    const float center_x = (rect.left + rect.right) * 0.5f + offset_x_;
    const float top = rect.top + offset_y_;
    const float bottom = rect.bottom + offset_y_;
    brush->SetStartPoint(D2D1::Point2F(center_x, top));
    brush->SetEndPoint(D2D1::Point2F(center_x, bottom));
    // 端帽用真正的半圆自绘：不依赖圆角矩形在极小尺寸下的半径钳制，
    // 也不会在细条上退化成直角；中段矩形压入端帽极小重叠以填住抗锯齿接缝
    target_->FillRectangle(
        D2D1::RectF(rect.left + offset_x_, top + cap - 0.05f, rect.right + offset_x_,
                    bottom - cap + 0.05f),
        brush);
    target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(center_x, top + cap), half, cap), brush);
    target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(center_x, bottom - cap), half, cap),
                         brush);
}

void Painter::FillGlassChip(const RectF& rect, float radius, const D2D1_COLOR_F& base,
                            const ChipTokens& chip, float alpha) {
    if (target_ == nullptr) {
        return;
    }
    const float unit = std::clamp(alpha, 0.0f, 1.0f);
    if (unit <= 0.004f) {
        return;
    }
    const D2D1_COLOR_F base_color = ScaleColorAlpha(base, unit);
    if (!ChipHasDecor(chip)) {
        FillRounded(rect, radius, base_color);
        return;
    }
    const D2D1_COLOR_F lead = ScaleColorAlpha(chip.lead, unit);
    const D2D1_COLOR_F tail = ScaleColorAlpha(chip.tail, unit);
    ID2D1LinearGradientBrush* fill = nullptr;
    if (lead.a > 0.0005f || tail.a > 0.0005f) {
        fill = ChipFillBrush(lead, base_color, tail);
    }
    if (fill != nullptr) {
        const RectF bounds{rect.left + offset_x_, rect.top + offset_y_,
                           rect.right + offset_x_, rect.bottom + offset_y_};
        SetCssGradientPoints(fill, bounds);
        target_->FillRoundedRectangle(
            D2D1::RoundedRect(ToD2D(rect, offset_x_, offset_y_), radius, radius), fill);
    } else {
        FillRounded(rect, radius, base_color);
    }
    const D2D1_COLOR_F rim_top = ScaleColorAlpha(chip.rim_top, unit);
    const D2D1_COLOR_F rim_bottom = ScaleColorAlpha(chip.rim_bottom, unit);
    if (rim_top.a <= 0.0005f && rim_bottom.a <= 0.0005f) {
        return;
    }
    ID2D1LinearGradientBrush* rim = ChipRimBrush(rim_top, rim_bottom);
    if (rim == nullptr) {
        return;
    }
    const RectF inset{rect.left + 0.5f, rect.top + 0.5f, rect.right - 0.5f, rect.bottom - 0.5f};
    rim->SetStartPoint(D2D1::Point2F(0.0f, inset.top + offset_y_));
    rim->SetEndPoint(D2D1::Point2F(0.0f, inset.bottom + offset_y_));
    const float rim_radius = std::max(0.0f, radius - 0.5f);
    target_->DrawRoundedRectangle(
        D2D1::RoundedRect(ToD2D(inset, offset_x_, offset_y_), rim_radius, rim_radius), rim, 1.0f);
}

void Painter::FillGlassEllipse(float center_x, float center_y, float radius_x, float radius_y,
                               const D2D1_COLOR_F& base, const ChipTokens& chip, float alpha) {
    if (target_ == nullptr) {
        return;
    }
    const float unit = std::clamp(alpha, 0.0f, 1.0f);
    if (unit <= 0.004f) {
        return;
    }
    const D2D1_COLOR_F base_color = ScaleColorAlpha(base, unit);
    if (!ChipHasDecor(chip)) {
        FillEllipse(center_x, center_y, radius_x, radius_y, base_color);
        return;
    }
    const D2D1_POINT_2F center = D2D1::Point2F(center_x + offset_x_, center_y + offset_y_);
    const D2D1_COLOR_F lead = ScaleColorAlpha(chip.lead, unit);
    const D2D1_COLOR_F tail = ScaleColorAlpha(chip.tail, unit);
    ID2D1LinearGradientBrush* fill = nullptr;
    if (lead.a > 0.0005f || tail.a > 0.0005f) {
        fill = ChipFillBrush(lead, base_color, tail);
    }
    if (fill != nullptr) {
        const RectF bounds{center.x - radius_x, center.y - radius_y, center.x + radius_x,
                           center.y + radius_y};
        SetCssGradientPoints(fill, bounds);
        target_->FillEllipse(D2D1::Ellipse(center, radius_x, radius_y), fill);
    } else {
        FillEllipse(center_x, center_y, radius_x, radius_y, base_color);
    }
    const D2D1_COLOR_F rim_top = ScaleColorAlpha(chip.rim_top, unit);
    const D2D1_COLOR_F rim_bottom = ScaleColorAlpha(chip.rim_bottom, unit);
    if (rim_top.a <= 0.0005f && rim_bottom.a <= 0.0005f) {
        return;
    }
    ID2D1LinearGradientBrush* rim = ChipRimBrush(rim_top, rim_bottom);
    if (rim == nullptr) {
        return;
    }
    rim->SetStartPoint(D2D1::Point2F(0.0f, center.y - radius_y + 0.5f));
    rim->SetEndPoint(D2D1::Point2F(0.0f, center.y + radius_y - 0.5f));
    target_->DrawEllipse(D2D1::Ellipse(center, std::max(0.0f, radius_x - 0.5f),
                                       std::max(0.0f, radius_y - 0.5f)),
                         rim, 1.0f);
}

bool Painter::EnsureGrain(const D2D1_COLOR_F& color) {
    if (target_ == nullptr) {
        return false;
    }
    const auto channel = [](float value) {
        return static_cast<std::uint32_t>(
            std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    const std::array<std::uint32_t, 4> key{
        channel(color.r), channel(color.g), channel(color.b), 0};
    if (grain_valid_ && grain_brush_ && key == grain_key_) {
        return true;
    }
    grain_bitmap_.Reset();
    grain_brush_.Reset();
    grain_valid_ = false;

    // 确定性噪点瓦片：同色只生成一次，平铺时不产生可见图案或逐帧闪烁。
    constexpr int kSize = 64;
    std::vector<std::uint32_t> pixels(static_cast<size_t>(kSize) * kSize);
    std::uint32_t state = 0x9E3779B9u;
    for (auto& pixel : pixels) {
        state = state * 1664525u + 1013904223u;
        const std::uint32_t noise = (state >> 24) & 0xFFu;
        const std::uint32_t alpha = 64u + (noise * 191u) / 255u;
        const std::uint32_t red = (key[0] * alpha) / 255u;
        const std::uint32_t green = (key[1] * alpha) / 255u;
        const std::uint32_t blue = (key[2] * alpha) / 255u;
        // 预乘 BGRA：低字节为 B，其后 G、R、A。
        pixel = (alpha << 24) | (red << 16) | (green << 8) | blue;
    }
    const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    HRESULT hr = target_->CreateBitmap(D2D1::SizeU(kSize, kSize), pixels.data(),
                                       kSize * 4, properties, &grain_bitmap_);
    if (FAILED(hr) || !grain_bitmap_) {
        return false;
    }
    const D2D1_BITMAP_BRUSH_PROPERTIES brush_properties = D2D1::BitmapBrushProperties(
        D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP,
        D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    hr = target_->CreateBitmapBrush(grain_bitmap_.Get(), brush_properties, &grain_brush_);
    if (FAILED(hr) || !grain_brush_) {
        grain_bitmap_.Reset();
        return false;
    }
    grain_key_ = key;
    grain_valid_ = true;
    return true;
}

void Painter::FillGrain(const RectF& rect, float radius, const D2D1_COLOR_F& color,
                        float alpha) {
    if (target_ == nullptr || alpha <= 0.001f || rect.width() <= 0.0f ||
        rect.height() <= 0.0f) {
        return;
    }
    if (!EnsureGrain(color)) {
        return;
    }
    if (!PushRoundedClip(rect, radius)) {
        return;
    }
    grain_brush_->SetOpacity(std::clamp(alpha, 0.0f, 1.0f));
    target_->FillRectangle(ToD2D(rect, offset_x_, offset_y_), grain_brush_.Get());
    PopRoundedClip();
}

void Painter::FillRect(const RectF& rect, const D2D1_COLOR_F& color) {
    ID2D1SolidColorBrush* brush = Brush(color);
    if (brush == nullptr) {
        return;
    }
    target_->FillRectangle(ToD2D(rect, offset_x_, offset_y_), brush);
}

void Painter::FillEllipse(float center_x, float center_y, float radius_x, float radius_y,
                          const D2D1_COLOR_F& color) {
    ID2D1SolidColorBrush* brush = Brush(color);
    if (brush == nullptr) {
        return;
    }
    target_->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(center_x + offset_x_, center_y + offset_y_), radius_x,
                      radius_y),
        brush);
}

void Painter::FillTriangle(float x1, float y1, float x2, float y2, float x3, float y3,
                           const D2D1_COLOR_F& color) {
    if (target_ == nullptr || graphics_.d2d_factory() == nullptr) {
        return;
    }
    ID2D1SolidColorBrush* brush = Brush(color);
    if (brush == nullptr) {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geometry;
    if (FAILED(graphics_.d2d_factory()->CreatePathGeometry(&geometry)) || !geometry) {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geometry->Open(&sink)) || !sink) {
        return;
    }
    sink->BeginFigure(D2D1::Point2F(x1 + offset_x_, y1 + offset_y_), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(x2 + offset_x_, y2 + offset_y_));
    sink->AddLine(D2D1::Point2F(x3 + offset_x_, y3 + offset_y_));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) {
        return;
    }
    target_->FillGeometry(geometry.Get(), brush);
}

void Painter::DrawLine(float x1, float y1, float x2, float y2, const D2D1_COLOR_F& color,
                       float stroke_width) {
    ID2D1SolidColorBrush* brush = Brush(color);
    if (brush == nullptr) {
        return;
    }
    target_->DrawLine(D2D1::Point2F(x1 + offset_x_, y1 + offset_y_),
                      D2D1::Point2F(x2 + offset_x_, y2 + offset_y_), brush, stroke_width);
}

IDWriteInlineObject* Painter::EllipsisSign(TextStyle style) {
    const size_t index = static_cast<size_t>(style);
    if (index >= ellipsis_signs_.size()) {
        return nullptr;
    }
    if (ellipsis_attempted_[index]) {
        return ellipsis_signs_[index].Get();
    }
    ellipsis_attempted_[index] = true;
    IDWriteTextFormat* format = graphics_.format(style);
    if (graphics_.dwrite() != nullptr && format != nullptr) {
        const HRESULT hr =
            graphics_.dwrite()->CreateEllipsisTrimmingSign(format, &ellipsis_signs_[index]);
        if (FAILED(hr)) {
            // 签名失败会让单行截断退化为硬裁：必须可观测，否则长文本会静默被切字
            Log::Warn("省略号裁剪签名创建失败 hr=" + std::to_string(hr));
        }
    }
    return ellipsis_signs_[index].Get();
}

std::size_t Painter::LayoutKeyHash::operator()(const LayoutKey& key) const {
    std::size_t hash = std::hash<std::wstring>{}(key.text);
    auto combine = [&hash](std::size_t value) {
        hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
    };
    combine(static_cast<std::size_t>(key.style));
    combine(static_cast<std::size_t>(key.width));
    combine(static_cast<std::size_t>(key.height));
    combine(static_cast<std::size_t>(key.alignment));
    combine(static_cast<std::size_t>(key.paragraph));
    combine(key.ellipsis ? 1u : 0u);
    combine(static_cast<std::size_t>(key.usage));
    return hash;
}

IDWriteTextLayout* Painter::LayoutFor(const std::wstring& text, TextStyle style, float width,
                                      float height, DWRITE_TEXT_ALIGNMENT alignment,
                                      DWRITE_PARAGRAPH_ALIGNMENT paragraph, bool ellipsis,
                                      LayoutUsage usage) {
    if (graphics_.dwrite() == nullptr) {
        return nullptr;
    }
    IDWriteTextFormat* format = graphics_.format(style);
    if (format == nullptr) {
        return nullptr;
    }
    LayoutKey key;
    key.text = text;
    key.style = style;
    key.width = static_cast<int>(std::lround(std::max(1.0f, width)));
    key.height = static_cast<int>(std::lround(std::max(1.0f, height)));
    key.alignment = static_cast<int>(alignment);
    key.paragraph = static_cast<int>(paragraph);
    key.ellipsis = ellipsis;
    key.usage = usage;
    if (auto* found = layouts_.Find(key)) {
        return found->Get();
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    HRESULT hr = graphics_.dwrite()->CreateTextLayout(text.c_str(),
                                                      static_cast<UINT32>(text.size()),
                                                      format,
                                                      std::max(1.0f, width),
                                                      std::max(1.0f, height),
                                                      &layout);
    if (FAILED(hr) || !layout) {
        return nullptr;
    }
    layout->SetTextAlignment(alignment);
    layout->SetParagraphAlignment(paragraph);
    if (ellipsis) {
        if (IDWriteInlineObject* sign = EllipsisSign(style)) {
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            layout->SetTrimming(&trimming, sign);
        }
    }
    auto* inserted = layouts_.Insert(key, std::move(layout));
    return inserted != nullptr ? inserted->Get() : nullptr;
}

void Painter::DrawText(const std::wstring& text, TextStyle style, const D2D1_COLOR_F& color,
                       const RectF& rect, DWRITE_TEXT_ALIGNMENT alignment,
                       DWRITE_PARAGRAPH_ALIGNMENT paragraph, bool ellipsis) {
    if (text.empty() || target_ == nullptr) {
        return;
    }
    ID2D1SolidColorBrush* brush = Brush(color);
    if (brush == nullptr) {
        return;
    }
    IDWriteTextLayout* layout = LayoutFor(text, style, rect.width(), rect.height(), alignment,
                                          paragraph, ellipsis, LayoutUsage::Draw);
    if (layout == nullptr) {
        return;
    }
    target_->DrawTextLayout(D2D1::Point2F(rect.left + offset_x_, rect.top + offset_y_),
                            layout, brush);
}

ID2D1Bitmap* Painter::BitmapFor(const ImageRef& image) {
    if (!image || image->pixels.empty() || target_ == nullptr) {
        return nullptr;
    }
    const auto found = images_.find(image->id);
    if (found != images_.end()) {
        found->second.used = ++use_clock_;
        return found->second.bitmap.Get();
    }
    const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    const UINT32 pitch = static_cast<UINT32>(image->width) * 4u;
    HRESULT hr = target_->CreateBitmap(
        D2D1::SizeU(static_cast<UINT32>(image->width), static_cast<UINT32>(image->height)),
        image->pixels.data(), pitch, &properties, &bitmap);
    if (FAILED(hr) || !bitmap) {
        Log::Warn("图标位图创建失败");
        return nullptr;
    }
    auto inserted = images_.emplace(image->id, BitmapEntry{std::move(bitmap), ++use_clock_});
    TrimCache(images_, kMaxImages);
    return inserted.first->second.bitmap.Get();
}

bool Painter::DrawImage(const ImageRef& image, const RectF& rect, float opacity, float radius) {
    ID2D1Bitmap* bitmap = BitmapFor(image);
    if (bitmap == nullptr) {
        return false;
    }
    const bool clipped = radius > 0.0f && PushRoundedClip(rect, radius);
    const D2D1_RECT_F destination = ToD2D(rect, offset_x_, offset_y_);
    if (context_) {
        // 多采样线性插值专为缩小设计：图标从高分辨率源缩到 28dip 时
        // 不会像单点线性采样那样遗漏像素边缘，避免锯齿与闪烁。
        context_->DrawBitmap(bitmap, destination, std::clamp(opacity, 0.0f, 1.0f),
                             D2D1_INTERPOLATION_MODE_MULTI_SAMPLE_LINEAR, nullptr);
    } else {
        target_->DrawBitmap(bitmap, destination, std::clamp(opacity, 0.0f, 1.0f),
                            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
    }
    if (clipped) {
        PopRoundedClip();
    }
    return true;
}

bool Painter::EnsureClipLayer(int depth) {
    if (target_ == nullptr || depth < 0) {
        return false;
    }
    if (clip_layers_.size() <= static_cast<size_t>(depth)) {
        clip_layers_.resize(static_cast<size_t>(depth) + 1);
    }
    auto& layer = clip_layers_[static_cast<size_t>(depth)];
    if (!layer &&
        (FAILED(target_->CreateLayer(D2D1::SizeF(1024.0f, 1024.0f), &layer)) || !layer)) {
        return false;
    }
    return true;
}

bool Painter::PushAxisClip(const RectF& rect) {
    if (target_ == nullptr || rect.width() <= 0.0f || rect.height() <= 0.0f) {
        return false;
    }
    if (!layers_.PushAxis()) {
        return false;
    }
    target_->PushAxisAlignedClip(ToD2D(rect, offset_x_, offset_y_),
                                 D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    return true;
}

void Painter::PopAxisClip() {
    if (target_ == nullptr || !layers_.PopAxis()) {
        return;
    }
    target_->PopAxisAlignedClip();
}

bool Painter::DrawImageMirrored(const ImageRef& image, const RectF& rect, float opacity) {
    ID2D1Bitmap* bitmap = BitmapFor(image);
    if (bitmap == nullptr || target_ == nullptr || rect.width() <= 0.0f ||
        rect.height() <= 0.0f) {
        return false;
    }
    const D2D1_RECT_F destination = ToD2D(rect, offset_x_, offset_y_);
    D2D1_MATRIX_3X2_F previous{};
    target_->GetTransform(&previous);
    const float center_y = (destination.top + destination.bottom) * 0.5f;
    const D2D1_MATRIX_3X2_F flip =
        D2D1::Matrix3x2F::Scale(1.0f, -1.0f, D2D1::Point2F(0.0f, center_y));
    target_->SetTransform(flip * previous);
    const float alpha = std::clamp(opacity, 0.0f, 1.0f);
    if (context_) {
        context_->DrawBitmap(bitmap, destination, alpha,
                             D2D1_INTERPOLATION_MODE_MULTI_SAMPLE_LINEAR, nullptr);
    } else {
        target_->DrawBitmap(bitmap, destination, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                            nullptr);
    }
    target_->SetTransform(previous);
    return true;
}

float Painter::MeasureText(const std::wstring& text, TextStyle style) {
    if (target_ == nullptr || text.empty()) {
        return 0.0f;
    }
    // 用足够大的固定版心测量：缓存键稳定，重复调用只做一次哈希查找
    IDWriteTextLayout* layout = LayoutFor(text, style, 4096.0f, 64.0f,
                                          DWRITE_TEXT_ALIGNMENT_LEADING,
                                          DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false,
                                          LayoutUsage::Measure);
    if (layout == nullptr) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) {
        return 0.0f;
    }
    return metrics.widthIncludingTrailingWhitespace;
}

bool Painter::PushRoundedClip(const RectF& rect, float radius) {
    if (target_ == nullptr || layers_.rounded_depth() >= LayerStack::kMaxRoundedDepth ||
        !EnsureClipLayer(layers_.rounded_depth())) {
        return false;
    }
    const float r = std::clamp(radius, 0.0f, std::min(rect.width(), rect.height()) * 0.5f);
    ID2D1RoundedRectangleGeometry* geometry = RoundedGeometryFor(rect, r);
    if (geometry == nullptr) {
        return false;
    }
    auto& layer = clip_layers_[static_cast<size_t>(layers_.rounded_depth())];
    D2D1_LAYER_PARAMETERS parameters = D2D1::LayerParameters(
        ToD2D(rect, offset_x_, offset_y_), geometry,
        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target_->PushLayer(parameters, layer.Get());
    layers_.PushRounded();
    return true;
}

ID2D1RoundedRectangleGeometry* Painter::RoundedGeometryFor(const RectF& rect, float radius) {
    for (auto& entry : rounded_geometries_) {
        if (entry.radius == radius && entry.rect.left == rect.left &&
            entry.rect.top == rect.top && entry.rect.right == rect.right &&
            entry.rect.bottom == rect.bottom && entry.offset_x == offset_x_ &&
            entry.offset_y == offset_y_) {
            entry.used = ++use_clock_;
            return entry.geometry.Get();
        }
    }
    if (graphics_.d2d_factory() == nullptr) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> geometry;
    if (FAILED(graphics_.d2d_factory()->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(ToD2D(rect, offset_x_, offset_y_), radius, radius), &geometry)) ||
        !geometry) {
        return nullptr;
    }
    constexpr size_t kMaxRoundedGeometries = 32;
    if (rounded_geometries_.size() >= kMaxRoundedGeometries) {
        auto oldest = std::min_element(
            rounded_geometries_.begin(), rounded_geometries_.end(),
            [](const RoundedGeometryEntry& left, const RoundedGeometryEntry& right) {
                return left.used < right.used;
            });
        rounded_geometries_.erase(oldest);
    }
    rounded_geometries_.push_back(
        RoundedGeometryEntry{rect, radius, offset_x_, offset_y_, std::move(geometry),
                             ++use_clock_});
    return rounded_geometries_.back().geometry.Get();
}

void Painter::PopRoundedClip() {
    if (target_ != nullptr && layers_.PopRounded()) {
        target_->PopLayer();
    }
}

bool Painter::EnsureBrandGeometry() {
    if (brand_attempted_) {
        return brand_geometry_ != nullptr;
    }
    brand_attempted_ = true;
    if (graphics_.d2d_factory() == nullptr) {
        return false;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geometry;
    if (FAILED(graphics_.d2d_factory()->CreatePathGeometry(&geometry)) || !geometry) {
        return false;
    }
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geometry->Open(&sink)) || !sink) {
        return false;
    }
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    AddMirroredWing(sink.Get(), true, false);
    AddMirroredWing(sink.Get(), false, false);
    AddMirroredWing(sink.Get(), true, true);
    AddMirroredWing(sink.Get(), false, true);
    AddBody(sink.Get());
    if (FAILED(sink->Close())) {
        return false;
    }
    brand_geometry_ = std::move(geometry);
    return true;
}

bool Painter::EnsureBrandBrush() {
    if (brand_brush_) {
        return true;
    }
    if (target_ == nullptr) {
        return false;
    }
    const D2D1_GRADIENT_STOP stops[] = {
        {0.0f, Rgba(56.0f / 255.0f, 214.0f / 255.0f, 1.0f)},
        {0.35f, Rgba(108.0f / 255.0f, 125.0f / 255.0f, 1.0f)},
        {0.68f, Rgba(184.0f / 255.0f, 108.0f / 255.0f, 1.0f)},
        {1.0f, Rgba(1.0f, 123.0f / 255.0f, 200.0f / 255.0f)},
    };
    if (FAILED(target_->CreateGradientStopCollection(
            stops, static_cast<UINT32>(std::size(stops)), D2D1_GAMMA_2_2,
            D2D1_EXTEND_MODE_CLAMP, &brand_stops_)) ||
        !brand_stops_) {
        return false;
    }
    if (FAILED(target_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f),
                                                D2D1::Point2F(0.0f, 1.0f)),
            brand_stops_.Get(), &brand_brush_)) ||
        !brand_brush_) {
        return false;
    }
    return true;
}

void Painter::DrawBrandMark(float x, float y, float size, float opacity) {
    if (size <= 0.0f || opacity <= 0.0f || !EnsureBrandGeometry() || !EnsureBrandBrush()) {
        return;
    }
    D2D1_MATRIX_3X2_F previous{};
    target_->GetTransform(&previous);
    const float scale = size / 128.0f;
    const D2D1_MATRIX_3X2_F local =
        D2D1::Matrix3x2F::Scale(scale, scale) *
        D2D1::Matrix3x2F::Translation(x + offset_x_, y + offset_y_);
    target_->SetTransform(local * previous);
    // 渐变在 128 视图坐标中定义，随徽记整体缩放。
    brand_brush_->SetStartPoint(D2D1::Point2F(64.0f, 10.0f));
    brand_brush_->SetEndPoint(D2D1::Point2F(64.0f, 104.0f));
    brand_brush_->SetOpacity(std::clamp(opacity, 0.0f, 1.0f));
    target_->FillGeometry(brand_geometry_.Get(), brand_brush_.Get());
    brand_brush_->SetOpacity(1.0f);
    target_->SetTransform(previous);
}

void Painter::DrawLogo(float x, float y, float size, float opacity, float energy) {
    if (opacity <= 0.0f || size <= 0.0f || !EnsureLogo() || !logo_) {
        return;
    }
    const float opening = std::max(0.0f, energy);
    const float lift = size * kLogoLift * energy;
    const D2D1_RECT_F destination = D2D1::RectF(x + offset_x_,
                                                y + offset_y_ - lift,
                                                x + size + offset_x_,
                                                y + size + offset_y_ - lift);
    const auto draw_bitmap = [&](const D2D1_RECT_F& dest) {
        if (context_) {
            context_->DrawBitmap(logo_.Get(), dest, opacity,
                                 D2D1_INTERPOLATION_MODE_MULTI_SAMPLE_LINEAR, nullptr);
        } else {
            target_->DrawBitmap(logo_.Get(), dest, opacity,
                                D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
        }
    };
    const float upper_spread = size * kLogoUpperSpread * opening;
    // 前翅张幅不足半个像素时整枚绘制，避免动画起始帧在身体边缘出现硬切线
    if (upper_spread < 0.3f) {
        draw_bitmap(destination);
        return;
    }
    // 身体整条保留，前翅上抬外张、后翅仅轻移，振翅时下半身轮廓保持稳定
    const float center_x = x + size * 0.5f + offset_x_;
    const float body_half = size * kLogoBodyHalf;
    const float upper_rise = size * kLogoUpperRise * opening;
    const float lower_spread = size * kLogoLowerSpread * opening;
    const float split_y = y + size * kLogoWingSplit + offset_y_ - lift;
    const float top = destination.top - upper_rise - 1.0f;
    const float bottom = destination.bottom + 1.0f;
    target_->PushAxisAlignedClip(
        D2D1::RectF(center_x - body_half, top, center_x + body_half, bottom),
        D2D1_ANTIALIAS_MODE_ALIASED);
    draw_bitmap(destination);
    target_->PopAxisAlignedClip();
    target_->PushAxisAlignedClip(
        D2D1::RectF(destination.left - upper_spread - 1.0f, top, center_x - body_half,
                    split_y),
        D2D1_ANTIALIAS_MODE_ALIASED);
    draw_bitmap(D2D1::RectF(destination.left - upper_spread,
                            destination.top - upper_rise,
                            destination.right - upper_spread,
                            destination.bottom - upper_rise));
    target_->PopAxisAlignedClip();
    target_->PushAxisAlignedClip(
        D2D1::RectF(center_x + body_half, top, destination.right + upper_spread + 1.0f,
                    split_y),
        D2D1_ANTIALIAS_MODE_ALIASED);
    draw_bitmap(D2D1::RectF(destination.left + upper_spread,
                            destination.top - upper_rise,
                            destination.right + upper_spread,
                            destination.bottom - upper_rise));
    target_->PopAxisAlignedClip();
    target_->PushAxisAlignedClip(
        D2D1::RectF(destination.left - lower_spread - 1.0f, split_y, center_x - body_half,
                    bottom),
        D2D1_ANTIALIAS_MODE_ALIASED);
    draw_bitmap(D2D1::RectF(destination.left - lower_spread,
                            destination.top,
                            destination.right - lower_spread,
                            destination.bottom));
    target_->PopAxisAlignedClip();
    target_->PushAxisAlignedClip(
        D2D1::RectF(center_x + body_half, split_y, destination.right + lower_spread + 1.0f,
                    bottom),
        D2D1_ANTIALIAS_MODE_ALIASED);
    draw_bitmap(D2D1::RectF(destination.left + lower_spread,
                            destination.top,
                            destination.right + lower_spread,
                            destination.bottom));
    target_->PopAxisAlignedClip();
}

bool Painter::EnsureLogo() {
    if (logo_attempted_) {
        return logo_ != nullptr;
    }
    logo_attempted_ = true;
    if (target_ == nullptr || graphics_.wic() == nullptr) {
        return false;
    }
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(kLogoPngResourceId), RT_RCDATA);
    if (resource == nullptr) {
        Log::Error("未找到内嵌 Logo PNG 资源");
        return false;
    }
    HGLOBAL loaded = LoadResource(module, resource);
    const DWORD size = SizeofResource(module, resource);
    const void* data = loaded ? LockResource(loaded) : nullptr;
    if (data == nullptr || size == 0) {
        Log::Error("Logo PNG 资源读取失败");
        return false;
    }
    Microsoft::WRL::ComPtr<IStream> stream(
        SHCreateMemStream(static_cast<const BYTE*>(data), size));
    if (!stream) {
        Log::Error("Logo PNG 内存流创建失败");
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = graphics_.wic()->CreateDecoderFromStream(
        stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder);
    if (FAILED(hr) || !decoder) {
        Log::Error("Logo PNG 解码器创建失败");
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr) || !frame) {
        Log::Error("Logo PNG 帧读取失败");
        return false;
    }
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    hr = graphics_.wic()->CreateFormatConverter(&converter);
    if (FAILED(hr) || !converter) {
        Log::Error("Logo WIC 格式转换器创建失败");
        return false;
    }
    hr = converter->Initialize(frame.Get(),
                               GUID_WICPixelFormat32bppPBGRA,
                               WICBitmapDitherTypeNone,
                               nullptr,
                               0.0,
                               WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) {
        Log::Error("Logo WIC 格式转换失败");
        return false;
    }
    hr = target_->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &logo_);
    if (FAILED(hr)) {
        Log::Error("Logo D2D 位图创建失败");
        return false;
    }
    return true;
}

ID2D1Layer* Painter::EnsureFadeLayer(float width_dip, float height_dip) {
    if (target_ == nullptr) {
        return nullptr;
    }
    if (fade_layer_ && width_dip <= fade_width_ && height_dip <= fade_height_) {
        return fade_layer_.Get();
    }
    fade_layer_.Reset();
    fade_width_ = 0.0f;
    fade_height_ = 0.0f;
    if (FAILED(target_->CreateLayer(
            D2D1::SizeF(std::max(1.0f, width_dip), std::max(1.0f, height_dip)), &fade_layer_)) ||
        !fade_layer_) {
        return nullptr;
    }
    fade_width_ = width_dip;
    fade_height_ = height_dip;
    return fade_layer_.Get();
}

bool Painter::PushOpacity(const RectF& bounds, float opacity) {
    if (target_ == nullptr || layers_.opacity_active() || opacity >= 0.999f ||
        opacity <= 0.001f) {
        return false;
    }
    const float width = std::max(1.0f, bounds.width());
    const float height = std::max(1.0f, bounds.height());
    if (!opacity_layer_ || width > opacity_width_ || height > opacity_height_) {
        opacity_layer_.Reset();
        opacity_width_ = 0.0f;
        opacity_height_ = 0.0f;
        if (FAILED(target_->CreateLayer(D2D1::SizeF(width, height), &opacity_layer_)) ||
            !opacity_layer_) {
            return false;
        }
        opacity_width_ = width;
        opacity_height_ = height;
    }
    D2D1_LAYER_PARAMETERS parameters = D2D1::LayerParameters(
        ToD2D(bounds, offset_x_, offset_y_), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
        D2D1::IdentityMatrix(), std::clamp(opacity, 0.0f, 1.0f), nullptr);
    target_->PushLayer(parameters, opacity_layer_.Get());
    layers_.PushOpacity();
    return true;
}

void Painter::PopOpacity() {
    if (target_ != nullptr && layers_.PopOpacity()) {
        target_->PopLayer();
    }
}

bool Painter::PushHorizontalFade(const RectF& bounds, float fade_left, float fade_right) {
    if (target_ == nullptr || text_fade_active_) {
        return false;
    }
    const float width = bounds.width();
    const float height = bounds.height();
    if (!(width > 0.0f) || !(height > 0.0f)) {
        return false;
    }
    const float left = std::clamp(fade_left, 0.0f, width * 0.5f);
    const float right = std::clamp(fade_right, 0.0f, width * 0.5f);
    if (!(left > 0.0f) || !(right > 0.0f) || left + right >= width) {
        return false;
    }
    if (!text_fade_layer_ || width > text_fade_width_ || height > text_fade_height_) {
        text_fade_layer_.Reset();
        text_fade_width_ = 0.0f;
        text_fade_height_ = 0.0f;
        if (FAILED(target_->CreateLayer(D2D1::SizeF(std::max(1.0f, width),
                                                    std::max(1.0f, height)),
                                        &text_fade_layer_)) ||
            !text_fade_layer_) {
            return false;
        }
        text_fade_width_ = width;
        text_fade_height_ = height;
    }
    // 停靠点与合成器条带遮罩同源：两端 alpha 归零，中间实心区连续可读
    const bool stops_changed =
        !text_fade_stops_ || text_fade_stop_width_ != width ||
        text_fade_stop_left_ != left || text_fade_stop_right_ != right;
    if (stops_changed) {
        const D2D1_GRADIENT_STOP stops[4] = {
            {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
            {left / width, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)},
            {1.0f - right / width, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)},
            {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
        };
        text_fade_stops_.Reset();
        text_fade_brush_.Reset();
        if (FAILED(target_->CreateGradientStopCollection(stops, 4, D2D1_GAMMA_1_0,
                                                         D2D1_EXTEND_MODE_CLAMP,
                                                         &text_fade_stops_)) ||
            !text_fade_stops_) {
            return false;
        }
        text_fade_stop_width_ = width;
        text_fade_stop_left_ = left;
        text_fade_stop_right_ = right;
    }
    const D2D1_RECT_F target_bounds = ToD2D(bounds, offset_x_, offset_y_);
    const D2D1_POINT_2F start = D2D1::Point2F(target_bounds.left, target_bounds.top);
    const D2D1_POINT_2F end = D2D1::Point2F(target_bounds.right, target_bounds.top);
    if (!text_fade_brush_) {
        if (FAILED(target_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(start, end),
                text_fade_stops_.Get(), &text_fade_brush_)) ||
            !text_fade_brush_) {
            return false;
        }
    } else {
        text_fade_brush_->SetStartPoint(start);
        text_fade_brush_->SetEndPoint(end);
    }
    D2D1_LAYER_PARAMETERS parameters = D2D1::LayerParameters(
        target_bounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
        D2D1::IdentityMatrix(), 1.0f, text_fade_brush_.Get());
    target_->PushLayer(parameters, text_fade_layer_.Get());
    text_fade_active_ = true;
    return true;
}

void Painter::PopHorizontalFade() {
    if (target_ == nullptr || !text_fade_active_) {
        return;
    }
    target_->PopLayer();
    text_fade_active_ = false;
}

}  // namespace gw

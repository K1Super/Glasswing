// OLE 拖拽影像离屏合成器：图标（或占位字形）与系统式文件名文字在 WIC 位图上完成光栅化。
// 拖出会话在界面线程同步启动，取图绝不允许跨进程外壳调用——
// 缓存未命中时由本文件以同一设计语言绘制占位影像，保证拖拽视觉恒定存在。
#include "ui/core/render/drag_image.h"

#include "ui/core/render/graphics.h"
#include "ui/core/render/painter.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

namespace gw::drag_image {
namespace {

using Microsoft::WRL::ComPtr;

// 拖拽影像与系统拖拽一致：文件名不带任何底板，直接悬在图标下方；
// 白字加一圈柔和暗影描边，浅色与深色桌面上都可读，不随主题染色也不引入暖色
constexpr D2D1_COLOR_F kNameText{1.0f, 1.0f, 1.0f, 0.96f};
constexpr D2D1_COLOR_F kNameShadow{0.0f, 0.0f, 0.0f, 0.72f};
constexpr D2D1_COLOR_F kPlaceholderFill{0.08f, 0.08f, 0.08f, 0.60f};
constexpr D2D1_COLOR_F kGlyph{1.0f, 1.0f, 1.0f, 0.85f};

RectF InsetRect(const RectF& rect, float amount) {
    return {rect.left + amount, rect.top + amount, rect.right - amount, rect.bottom - amount};
}

// 占位字形与暂存格 DrawFileIcon 同源：文档页与文件夹两族，
// 几何按 26dip 设计框给出，在任何图标位上等比放大
void DrawPlaceholderGlyph(Painter& painter, const RectF& icon_box, bool folder) {
    const float scale = std::min(icon_box.width(), icon_box.height()) / 26.0f;
    const float cx = (icon_box.left + icon_box.right) * 0.5f;
    const float cy = (icon_box.top + icon_box.bottom) * 0.5f;
    if (folder) {
        painter.FillRounded({cx - 9.0f * scale, cy - 8.0f * scale, cx - 1.0f * scale,
                             cy - 3.0f * scale}, 1.0f * scale, kGlyph);
        painter.FillRounded({cx - 9.0f * scale, cy - 5.0f * scale, cx + 9.0f * scale,
                             cy + 8.0f * scale}, 2.0f * scale, kGlyph);
        return;
    }
    const RectF page{icon_box.left + 7.0f * scale, icon_box.top + 4.0f * scale,
                     icon_box.right - 7.0f * scale, icon_box.bottom - 4.0f * scale};
    painter.DrawRoundedHairline(page, 2.0f * scale, kGlyph, std::max(1.0f, scale));
    painter.DrawLine(page.left + 4.0f * scale, page.top + 8.0f * scale,
                     page.right - 4.0f * scale, page.top + 8.0f * scale, kGlyph,
                     std::max(1.0f, scale));
    painter.DrawLine(page.left + 4.0f * scale, page.top + 12.0f * scale,
                     page.right - 6.0f * scale, page.top + 12.0f * scale, kGlyph,
                     std::max(1.0f, scale));
}

// 小尺寸测量画布：文本测宽只需要绑定目标，不需要真实成图
ComPtr<IWICBitmap> CreateMeasureBitmap(IWICImagingFactory* wic) {
    ComPtr<IWICBitmap> bitmap;
    if (wic == nullptr ||
        FAILED(wic->CreateBitmap(4, 4, GUID_WICPixelFormat32bppPBGRA,
                                 WICBitmapCacheOnDemand, &bitmap)) ||
        bitmap == nullptr) {
        return nullptr;
    }
    return bitmap;
}

ComPtr<IWICBitmap> CreateCanvasBitmap(IWICImagingFactory* wic, int width_px, int height_px) {
    ComPtr<IWICBitmap> bitmap;
    if (wic == nullptr ||
        FAILED(wic->CreateBitmap(static_cast<UINT>(width_px), static_cast<UINT>(height_px),
                                 GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand,
                                 &bitmap)) ||
        bitmap == nullptr) {
        return nullptr;
    }
    return bitmap;
}

bool BindRenderTarget(Graphics& graphics, IWICBitmap* bitmap, ComPtr<ID2D1RenderTarget>* out) {
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1RenderTarget> target;
    if (FAILED(graphics.d2d_factory()->CreateWicBitmapRenderTarget(bitmap, properties,
                                                                  &target)) ||
        target == nullptr) {
        return false;
    }
    target->SetDpi(96.0f, 96.0f);
    *out = std::move(target);
    return true;
}

// 测量与成图之间的中间量：布局、画布像素尺寸与光标锚点一次算清
struct PreparedCanvas {
    DragGhostLayout layout{};
    POINT canvas_px{0, 0};
    POINT offset{0, 0};
};

PreparedCanvas MeasureAndLayout(Graphics& graphics,
                                const std::wstring& display_name,
                                int icon_px) {
    PreparedCanvas prepared;
    const float scale = static_cast<float>(icon_px) / kIconDip;
    ComPtr<IWICBitmap> measure_bitmap = CreateMeasureBitmap(graphics.wic());
    ComPtr<ID2D1RenderTarget> measure_target;
    if (!BindRenderTarget(graphics, measure_bitmap.Get(), &measure_target)) {
        return prepared;
    }
    Painter measure_painter(graphics);
    if (!measure_painter.BeginFrame(measure_target.Get(), 0)) {
        return prepared;
    }
    const float measured = measure_painter.MeasureText(display_name, TextStyle::MicroStrong);
    prepared.layout = DragGhostLayoutFor(measured, icon_px);
    prepared.offset = prepared.layout.offset;
    prepared.canvas_px = POINT{
        static_cast<LONG>(std::lround(prepared.layout.canvas.width() * scale)),
        static_cast<LONG>(std::lround(prepared.layout.canvas.height() * scale))};
    return prepared;
}

}  // namespace

DragGhost ComposeFileDragImage(Graphics& graphics,
                               const ImageRef& icon,
                               const std::wstring& display_name,
                               bool folder,
                               int icon_px) {
    DragGhost ghost;
    if (icon_px <= 0 || graphics.d2d_factory() == nullptr || graphics.wic() == nullptr) {
        return ghost;
    }
    const float scale = static_cast<float>(icon_px) / kIconDip;
    // 先测量文本宽度得到真实布局，画布与布局完全同形，
    // 否则影像右侧会留下死透明区；一次拖出只做两次本地分配
    const PreparedCanvas prepared = MeasureAndLayout(graphics, display_name, icon_px);
    if (prepared.canvas_px.x <= 0 || prepared.canvas_px.y <= 0) {
        return ghost;
    }
    const int width_px = static_cast<int>(prepared.canvas_px.x);
    const int height_px = static_cast<int>(prepared.canvas_px.y);
    ComPtr<IWICBitmap> canvas =
        CreateCanvasBitmap(graphics.wic(), width_px, height_px);
    ComPtr<ID2D1RenderTarget> target;
    if (!BindRenderTarget(graphics, canvas.Get(), &target)) {
        return ghost;
    }
    target->BeginDraw();
    target->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
    target->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    Painter painter(graphics);
    if (!painter.BeginFrame(target.Get(), 0)) {
        target->EndDraw();
        return ghost;
    }
    const DragGhostLayout& layout = prepared.layout;
    if (icon) {
        // 真实图标直接铺满图标位：源像素与位图同尺寸，插值只发生在非整数缩放
        painter.DrawImage(icon, layout.icon, 1.0f, 0.0f);
    } else {
        // 占位态：图标位铺中性底板再绘制字形，浅色与深色桌面同样可读
        painter.FillRounded(InsetRect(layout.icon, -3.0f), 12.0f, kPlaceholderFill);
        DrawPlaceholderGlyph(painter, layout.icon, folder);
    }
    if (!display_name.empty()) {
        if (painter.PushAxisClip(InsetRect(layout.label, -2.0f))) {
            // 系统式拖拽名：无背景底板，仅暗影描边 + 白字，适配任意桌面底色
            constexpr float kShadowOffsets[4][2] = {
                {-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f}};
            for (const auto& offset : kShadowOffsets) {
                const RectF shadow{layout.label.left + offset[0],
                                   layout.label.top + offset[1],
                                   layout.label.right + offset[0],
                                   layout.label.bottom + offset[1]};
                painter.DrawText(display_name, TextStyle::MicroStrong, kNameShadow, shadow,
                                 DWRITE_TEXT_ALIGNMENT_CENTER,
                                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            }
            painter.DrawText(display_name, TextStyle::MicroStrong, kNameText, layout.label,
                             DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                             true);
            painter.PopAxisClip();
        }
    }
    if (FAILED(target->EndDraw())) {
        return ghost;
    }
    // WIC 位图行距可能大于宽度×4：逐行拷贝，避免把行尾填充读进像素
    ComPtr<IWICBitmapLock> lock;
    if (FAILED(canvas->Lock(nullptr, WICBitmapLockRead, &lock)) || lock == nullptr) {
        return ghost;
    }
    UINT stride = 0;
    UINT data_size = 0;
    BYTE* data = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&data_size, &data)) ||
        data == nullptr) {
        return ghost;
    }
    const size_t row_bytes = static_cast<size_t>(width_px) * 4u;
    std::vector<std::uint8_t> pixels;
    pixels.reserve(static_cast<size_t>(height_px) * row_bytes);
    for (int row = 0; row < height_px; ++row) {
        const BYTE* source = data + static_cast<size_t>(row) * stride;
        pixels.insert(pixels.end(), source, source + row_bytes);
    }
    ghost.image = MakeImageRef(width_px, height_px, std::move(pixels));
    if (ghost.image) {
        ghost.offset = prepared.offset;
    }
    return ghost;
}

}  // namespace gw::drag_image

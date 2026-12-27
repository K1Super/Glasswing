// P3 验收矩阵：主题 × DPI × 高对比、布局与命中同源、绘制预算、
// 媒体标题与进度语义、暂存准入与上限、唤醒收敛、适配器选择。
// 全部为纯函数与临时目录夹具，不启动界面、不触碰真实用户目录。
#include "platform/media/media_timeline.h"
#include "platform/storage/file_status.h"
#include "platform/storage/staging_store.h"
#include "ui/core/motion/resume_policy.h"
#include "ui/core/render/display_adapter_policy.h"
#include "ui/core/theme/contrast.h"
#include "ui/core/theme/theme.h"
#include "ui/core/window/draw_budget.h"
#include "ui/core/window/frame_driver.h"
#include "ui/island/island_drop_policy.h"
#include "ui/island/island_layout.h"
#include "ui/island/island_text.h"
#include "ui/taskbar/dock/dock_layout.h"
#include "ui/taskbar/preview/preview_layout.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <string>
#include <type_traits>
#include <vector>

namespace {

void Check(bool condition, const char* message, int* checks, int* failures) {
    ++*checks;
    if (!condition) {
        ++*failures;
        std::cout << "FAIL: " << message << "\n";
    }
}

bool Near(float first, float second, float tolerance = 0.01f) {
    return std::abs(first - second) <= tolerance;
}

bool ColorEquals(const D2D1_COLOR_F& first, const D2D1_COLOR_F& second) {
    return Near(first.r, second.r, 1e-4f) && Near(first.g, second.g, 1e-4f) &&
           Near(first.b, second.b, 1e-4f) && Near(first.a, second.a, 1e-4f);
}

bool FiniteColor(const D2D1_COLOR_F& color) {
    const float channels[] = {color.r, color.g, color.b, color.a};
    for (const float value : channels) {
        if (!std::isfinite(value) || value < -1e-4f || value > 1.0f + 1e-4f) {
            return false;
        }
    }
    return true;
}

float Luminance(const D2D1_COLOR_F& color) {
    return gw::contrast::RelativeLuminance(color);
}

void TestThemeMatrix(int* checks, int* failures) {
    const gw::ThemeKind kinds[] = {gw::ThemeKind::Glass, gw::ThemeKind::Frost,
                                   gw::ThemeKind::Prism, gw::ThemeKind::Reflection};
    const gw::Tone tones[] = {gw::Tone::Dark, gw::Tone::Light};
    const gw::SurfaceRole roles[] = {
        gw::SurfaceRole::Dock, gw::SurfaceRole::IslandCapsule, gw::SurfaceRole::Menu,
        gw::SurfaceRole::Tooltip, gw::SurfaceRole::Preview};

    for (const gw::ThemeKind kind : kinds) {
        for (const gw::Tone tone : tones) {
            for (const gw::SurfaceRole role : roles) {
                const gw::ThemeTokens tokens = gw::ResolveTheme(kind, tone, role);
                const gw::ThemeTokens again = gw::ResolveTheme(kind, tone, role);
                Check(gw::SameTokens(tokens, again), "主题解析必须为纯函数", checks, failures);
                Check(tokens.kind == kind, "主题解析必须保留主题身份", checks, failures);
                const gw::Tone expected =
                    kind == gw::ThemeKind::Frost ? tone : gw::Tone::Dark;
                Check(tokens.tone == expected, "只有磨砂主题跟随系统色调", checks, failures);
                bool finite = true;
                gw::VisitThemeTokens(tokens, [&finite](const auto& field) {
                    using Field = std::decay_t<decltype(field)>;
                    if constexpr (std::is_same_v<Field, D2D1_COLOR_F>) {
                        finite = finite && FiniteColor(field);
                    }
                });
                Check(finite, "主题矩阵全部颜色通道必须落在合法区间", checks, failures);
            }
        }
    }

    // 高对比：深底与浅底两组系统色，逐主题 × 逐表面映射
    gw::HighContrastColors dark_hc;
    dark_hc.enabled = true;
    dark_hc.window = D2D1_COLOR_F{0.0f, 0.0f, 0.0f, 1.0f};
    dark_hc.window_text = D2D1_COLOR_F{1.0f, 1.0f, 1.0f, 1.0f};
    dark_hc.gray_text = D2D1_COLOR_F{0.2f, 0.2f, 0.2f, 1.0f};
    gw::HighContrastColors light_hc;
    light_hc.enabled = true;
    light_hc.window = D2D1_COLOR_F{1.0f, 1.0f, 1.0f, 1.0f};
    light_hc.window_text = D2D1_COLOR_F{0.0f, 0.0f, 0.0f, 1.0f};
    light_hc.gray_text = D2D1_COLOR_F{0.6f, 0.6f, 0.6f, 1.0f};

    for (const gw::HighContrastColors& hc : {dark_hc, light_hc}) {
        for (const gw::ThemeKind kind : kinds) {
            for (const gw::Tone tone : tones) {
                for (const gw::SurfaceRole role : roles) {
                    const gw::ThemeTokens base = gw::ResolveTheme(kind, tone, role);
                    const gw::ThemeTokens mapped = gw::HighContrastTokens(base, hc);
                    Check(gw::SameTokens(mapped, gw::HighContrastTokens(base, hc)),
                          "高对比映射必须为纯函数", checks, failures);
                    Check(Near(mapped.surface.glass.a, 1.0f, 1e-4f),
                          "高对比材质必须完全不透明", checks, failures);
                    Check(!mapped.surface.blur, "高对比必须关闭背板模糊", checks, failures);
                    Check(Near(mapped.surface.grain_alpha, 0.0f, 1e-4f),
                          "高对比必须关闭颗粒", checks, failures);
                    Check(Near(mapped.surface.rim_glow.a, 0.0f, 1e-4f),
                          "高对比必须关闭内沿柔光", checks, failures);
                    Check(Near(mapped.surface.reflection_alpha, 0.0f, 1e-4f),
                          "高对比必须关闭倒影", checks, failures);
                    Check(Near(mapped.interaction.chip.lead.a, 0.0f, 1e-4f),
                          "高对比必须关闭渐变胶囊", checks, failures);
                    Check(ColorEquals(mapped.ink.primary, hc.window_text),
                          "高对比主墨必须使用系统前景色", checks, failures);
                    Check(ColorEquals(mapped.ink.danger, hc.window_text) &&
                              ColorEquals(mapped.ink.success, hc.window_text),
                          "高对比状态色必须落到系统墨色", checks, failures);
                    const float primary_ratio =
                        gw::contrast::ContrastRatio(Luminance(mapped.ink.primary),
                                                    Luminance(mapped.surface.glass));
                    Check(primary_ratio >= 7.0f, "高对比主文字对比度不低于 7:1", checks,
                          failures);
                    const float tertiary_ratio =
                        gw::contrast::ContrastRatio(Luminance(mapped.ink.tertiary),
                                                    Luminance(mapped.surface.glass));
                    Check(tertiary_ratio >= 3.0f, "高对比三级文字对比度不低于 3:1", checks,
                          failures);
                    Check(mapped.interaction.hover.a < mapped.interaction.selected.a &&
                              mapped.interaction.selected.a < mapped.interaction.pressed.a,
                          "高对比状态遮盖层级保持单调", checks, failures);
                }
            }
        }
    }
}

void TestLayoutDpiHitMatrix(int* checks, int* failures) {
    const unsigned dpis[] = {96, 120, 144, 168, 192, 225, 240, 288};
    const gw::IslandState states[] = {gw::IslandState::Compact, gw::IslandState::Peek,
                                      gw::IslandState::Expanded};
    const RECT monitor{0, 0, 1920, 1080};

    for (const unsigned dpi : dpis) {
        const float scale = static_cast<float>(dpi) / 96.0f;
        for (const gw::IslandState state : states) {
            const gw::IslandMetrics metrics = gw::MetricsFor(state);
            const RECT rect =
                gw::ComputeIslandWindowRect(monitor, 0, dpi, metrics, 0.0f);
            const int expected_width = std::max(
                1, static_cast<int>(std::lround((metrics.width + gw::metric::kWindowPad * 2.0f) *
                                                scale)));
            const int expected_height = std::max(
                1, static_cast<int>(std::lround((metrics.height + gw::metric::kWindowPad * 2.0f) *
                                                scale)));
            Check(rect.right - rect.left == expected_width,
                  "窗口像素宽度必须按有效 DPI 折算", checks, failures);
            Check(rect.bottom - rect.top == expected_height,
                  "窗口像素高度必须按有效 DPI 折算", checks, failures);
            Check(rect.left >= monitor.left && rect.right <= monitor.right,
                  "DPI 矩阵下窗口不得越出主屏", checks, failures);

            // 像素 → DIP → 命中的往返必须落在同一控件上
            const POINT center_px{(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
            const POINT center_dip =
                gw::DipPointFromPixels(POINT{center_px.x - rect.left, center_px.y - rect.top},
                                        dpi);
            gw::IslandHitInput input;
            input.state = state;
            input.x = static_cast<float>(center_dip.x);
            input.y = static_cast<float>(center_dip.y);
            const gw::IslandHit hit = gw::HitTestIsland(input);
            if (state == gw::IslandState::Expanded) {
                Check(hit.kind == gw::IslandHit::Kind::ContentSurface,
                      "展开面板中心命中内容表面", checks, failures);
            } else {
                Check(hit.kind == gw::IslandHit::Kind::Expand,
                      "胶囊与速览中心必须可展开", checks, failures);
            }
        }

        // 展开面板：页签、播放键、列表行、网格格子在 DPI 往返后仍命中自身
        const gw::IslandMetrics metrics = gw::MetricsFor(gw::IslandState::Expanded);
        const gw::IslandLayout media = gw::ComputeLayout(
            gw::IslandState::Expanded, gw::IslandTab::Media, metrics.width, metrics.height, 0);
        for (int tab = 0; tab < gw::kIslandTabCount; ++tab) {
            const gw::RectF& area = media.tab[tab];
            gw::IslandHitInput input;
            input.state = gw::IslandState::Expanded;
            input.tab = gw::IslandTab::Media;
            input.x = (area.left + area.right) * 0.5f;
            input.y = (area.top + area.bottom) * 0.5f;
            const POINT px{static_cast<LONG>(std::lround(input.x * scale)),
                           static_cast<LONG>(std::lround(input.y * scale))};
            const POINT dip = gw::DipPointFromPixels(px, dpi);
            input.x = static_cast<float>(dip.x);
            input.y = static_cast<float>(dip.y);
            const gw::IslandHit hit = gw::HitTestIsland(input);
            Check(hit.kind == gw::IslandHit::Kind::Tab && hit.index == tab,
                  "DPI 往返后页签命中自身", checks, failures);
        }

        gw::IslandHitInput play;
        play.state = gw::IslandState::Expanded;
        play.tab = gw::IslandTab::Media;
        play.media_available = true;
        play.media_can_toggle = true;
        play.x = (media.play.left + media.play.right) * 0.5f;
        play.y = (media.play.top + media.play.bottom) * 0.5f;
        Check(gw::HitTestIsland(play).kind == gw::IslandHit::Kind::Play,
              "DPI 矩阵下播放键命中自身", checks, failures);

        const gw::IslandLayout clipboard = gw::ComputeLayout(
            gw::IslandState::Expanded, gw::IslandTab::Clipboard, metrics.width, metrics.height,
            0);
        for (int row = 0; row < 3; ++row) {
            const gw::RectF area = gw::ListRowRect(clipboard, row, 0.0f);
            gw::IslandHitInput input;
            input.state = gw::IslandState::Expanded;
            input.tab = gw::IslandTab::Clipboard;
            input.clipboard_count = 3;
            input.x = (area.left + area.right) * 0.5f;
            input.y = (area.top + area.bottom) * 0.5f;
            const gw::IslandHit hit = gw::HitTestIsland(input);
            Check(hit.kind == gw::IslandHit::Kind::ClipboardRow && hit.index == row,
                  "DPI 矩阵下剪贴板行命中自身", checks, failures);
        }

        const gw::IslandLayout files = gw::ComputeLayout(
            gw::IslandState::Expanded, gw::IslandTab::Files, metrics.width, metrics.height, 8);
        for (int cell = 0; cell < 8; ++cell) {
            const gw::RectF area = gw::GridCellRect(files, cell, 0.0f);
            // 第三行超出可视区：未滚动时不可见，命中按内容矩形裁掉
            if ((area.top + area.bottom) * 0.5f > files.content.bottom) {
                continue;
            }
            gw::IslandHitInput input;
            input.state = gw::IslandState::Expanded;
            input.tab = gw::IslandTab::Files;
            input.file_count = 8;
            input.x = (area.left + area.right) * 0.5f;
            input.y = (area.top + area.bottom) * 0.5f;
            const gw::IslandHit hit = gw::HitTestIsland(input);
            Check(hit.kind == gw::IslandHit::Kind::FileCell && hit.index == cell,
                  "DPI 矩阵下暂存格命中自身", checks, failures);
        }

        const gw::IslandLayout shots = gw::ComputeLayout(
            gw::IslandState::Expanded, gw::IslandTab::Screenshots, metrics.width,
            metrics.height, 0);
        for (int row = 0; row < 3; ++row) {
            const gw::RectF area = gw::ListRowRect(shots, row, 0.0f);
            gw::IslandHitInput input;
            input.state = gw::IslandState::Expanded;
            input.tab = gw::IslandTab::Screenshots;
            input.screenshot_count = 3;
            input.x = (area.left + area.right) * 0.5f;
            input.y = (area.top + area.bottom) * 0.5f;
            const gw::IslandHit hit = gw::HitTestIsland(input);
            Check((hit.kind == gw::IslandHit::Kind::ScreenshotRow ||
                   hit.kind == gw::IslandHit::Kind::ScreenshotImage) &&
                      hit.index == row,
                  "DPI 矩阵下截图行命中自身", checks, failures);
        }

        // 面板外不命中：命中与绘制区域同源
        gw::IslandHitInput outside;
        outside.state = gw::IslandState::Expanded;
        outside.x = media.content.left - 12.0f;
        outside.y = (media.content.top + media.content.bottom) * 0.5f;
        Check(gw::HitTestIsland(outside).kind == gw::IslandHit::Kind::None,
              "面板矩形之外不得命中任何控件", checks, failures);
    }

    // 速览播放键：仅在媒体可用且可切换时可命中
    const gw::IslandMetrics peek = gw::MetricsFor(gw::IslandState::Peek);
    const gw::RectF play = gw::HoverPlayButton(peek);
    gw::IslandHitInput peek_hit;
    peek_hit.state = gw::IslandState::Peek;
    peek_hit.media_available = true;
    peek_hit.media_can_toggle = true;
    peek_hit.x = (play.left + play.right) * 0.5f;
    peek_hit.y = (play.top + play.bottom) * 0.5f;
    Check(gw::HitTestIsland(peek_hit).kind == gw::IslandHit::Kind::PeekPlay,
          "速览播放键命中自身", checks, failures);
    peek_hit.media_available = false;
    Check(gw::HitTestIsland(peek_hit).kind == gw::IslandHit::Kind::Expand,
          "无媒体时速览播放键位置回落为展开", checks, failures);
}

void TestFocusScrollFollow(int* checks, int* failures) {
    using gw::ScrollToRevealRow;
    Check(Near(ScrollToRevealRow(0, 3, 87.0f, 8.0f, 194.0f, 0.0f, 1000.0f), 0.0f),
          "首行已可见时不滚动", checks, failures);
    Check(Near(ScrollToRevealRow(3, 3, 87.0f, 8.0f, 100.0f, 0.0f, 1000.0f), 82.0f),
          "第二行焦点在矮视口中按最小位移入屏", checks, failures);
    Check(Near(ScrollToRevealRow(6, 3, 87.0f, 8.0f, 194.0f, 0.0f, 1000.0f), 83.0f),
          "第三行焦点按最小位移带入视口", checks, failures);
    Check(Near(ScrollToRevealRow(6, 3, 87.0f, 8.0f, 194.0f, 95.0f, 1000.0f), 95.0f),
          "已完整可见的焦点不改变滚动", checks, failures);
    Check(Near(ScrollToRevealRow(6, 3, 87.0f, 8.0f, 194.0f, 0.0f, 50.0f), 50.0f),
          "焦点滚动必须受最大滚动夹取", checks, failures);
    Check(Near(ScrollToRevealRow(3, 0, 56.0f, 4.0f, 100.0f, 80.0f, 1000.0f), 136.0f),
          "列表页按单列行号计算焦点滚动", checks, failures);
    Check(Near(ScrollToRevealRow(0, 3, 0.0f, 8.0f, 194.0f, 40.0f, 100.0f), 40.0f),
          "无效行高保持原滚动位置", checks, failures);
}

void TestDockPreviewMatrix(int* checks, int* failures) {
    const std::vector<SIZE> sources = {
        {1920, 1080}, {1280, 720}, {1024, 768}, {800, 600}, {1600, 900}};
    const float works[] = {720.0f, 960.0f, 1280.0f, 1920.0f};
    const unsigned dpis[] = {96, 144, 192};

    for (const float work : works) {
        Check(gw::PreviewVisibleCards(work) >= 1 && gw::PreviewVisibleCards(work) <= 4,
              "预览可见卡片数必须落在一到四之间", checks, failures);
        const gw::PreviewLayout layout = gw::ComputePreviewLayout(sources, 0, work);
        Check(layout.width_dip <= work + 0.01f, "预览面板不得超出工作区宽度", checks, failures);
        Check(layout.visible_count >= 1 && layout.visible_count <= 4 &&
                  layout.visible_count <= static_cast<int>(sources.size()),
              "预览可见卡片数必须落在窗口数与上限之内", checks, failures);
        Check(static_cast<int>(layout.cards.size()) == layout.visible_count,
              "预览卡片必须与可见数量一致", checks, failures);
        for (std::size_t index = 0; index < layout.cards.size(); ++index) {
            const gw::PreviewCardLayout& card = layout.cards[index];
            const float center_x = (card.card.left + card.card.right) * 0.5f;
            const float center_y = (card.card.top + card.card.bottom) * 0.5f;
            Check(gw::HitPreviewCard(layout, center_x, center_y) ==
                      static_cast<int>(index),
                  "预览卡片中心必须命中自身", checks, failures);
            Check(card.well.width() > 0.0f && card.well.height() > 0.0f,
                  "预览画面区必须具有正尺寸", checks, failures);
        }
        Check(gw::HitPreviewClose(layout, (layout.close.left + layout.close.right) * 0.5f,
                                  (layout.close.top + layout.close.bottom) * 0.5f),
              "预览关闭键命中自身", checks, failures);
        for (const unsigned dpi : dpis) {
            const RECT pixels = gw::PreviewRectToPixels(layout.cards.front().card, 100, 50, dpi);
            const float scale = static_cast<float>(dpi) / 96.0f;
            Check(pixels.left == 100 + static_cast<int>(std::lround(
                                         layout.cards.front().card.left * scale)),
                  "预览卡片像素左缘必须按 DPI 折算", checks, failures);
            Check(pixels.top == 50 + static_cast<int>(std::lround(
                                        layout.cards.front().card.top * scale)),
                  "预览卡片像素上缘必须按 DPI 折算", checks, failures);
        }
    }

    gw::DockModel model;
    for (int index = 0; index < 8; ++index) {
        gw::DockApp app;
        app.key = L"app-" + std::to_wstring(index);
        app.name = app.key;
        app.pinned = index < 2;
        app.pinned_index = index < 2 ? index : -1;
        app.running = index >= 2;
        model.apps.push_back(app);
    }
    model.pinned_count = 2;
    model.running_count = 6;

    const float widths[] = {320.0f, 480.0f, 720.0f, 1200.0f};
    const float offsets[] = {0.0f, 120.0f};
    for (const float width : widths) {
        for (const float offset : offsets) {
            const gw::DockLayout layout = gw::ComputeDockLayout(model, width, offset);
            Check(layout.width_dip <= width + 0.01f, "任务栏布局宽度不得超过上限", checks,
                  failures);
            Check(gw::HitDockBrand(layout, (layout.brand.left + layout.brand.right) * 0.5f,
                                   (layout.brand.top + layout.brand.bottom) * 0.5f),
                  "任务栏品牌格命中自身", checks, failures);
            for (const gw::DockCell& cell : layout.cells) {
                const float x = (cell.cell.left + cell.cell.right) * 0.5f;
                const float y = (cell.cell.top + cell.cell.bottom) * 0.5f;
                if (layout.viewport.width() > 0.0f &&
                    (x < layout.viewport.left || x > layout.viewport.right)) {
                    continue;
                }
                Check(gw::HitDockCell(layout, x, y) == cell.model_index,
                      "任务栏图标中心必须命中自身", checks, failures);
            }
        }
    }
}

void TestDrawCallBudget(int* checks, int* failures) {
    for (int kind = 0; kind <= static_cast<int>(gw::FrameSceneKind::Dock); ++kind) {
        const gw::FrameSceneKind scene = static_cast<gw::FrameSceneKind>(kind);
        const int base = gw::SceneBaseDrawCalls(scene);
        Check(base > 0, "每类窗口必须有正的绘制固定开销", checks, failures);
        Check(gw::DrawCallBudget(scene, gw::SceneElementCounts{}) == base,
              "零元素预算等于固定开销", checks, failures);

        gw::SceneElementCounts counts;
        int previous = base;
        const int steps[] = {1, 2, 4, 8, 16};
        for (const int step : steps) {
            counts.surfaces = step;
            const int current = gw::DrawCallBudget(scene, counts);
            Check(current >= previous, "绘制预算必须随表面数量单调不减", checks, failures);
            previous = current;
        }
        Check(gw::DrawCallBudget(scene, counts) == base + counts.surfaces * 2,
              "表面额度必须逐一计入", checks, failures);

        gw::SceneElementCounts negative;
        negative.surfaces = -4;
        negative.icons = -2;
        negative.text_runs = -3;
        negative.shapes = -1;
        negative.layers = -8;
        Check(gw::DrawCallBudget(scene, negative) == base,
              "负元素数量必须钳制为零", checks, failures);

        // 组合穷举：每个维度的额度独立且可加
        for (int surfaces = 0; surfaces <= 3; ++surfaces) {
            for (int icons = 0; icons <= 3; ++icons) {
                for (int texts = 0; texts <= 3; ++texts) {
                    gw::SceneElementCounts elements;
                    elements.surfaces = surfaces;
                    elements.icons = icons;
                    elements.text_runs = texts;
                    const int expected = base + surfaces * 2 + icons * 2 + texts * 2;
                    Check(gw::DrawCallBudget(scene, elements) == expected,
                          "绘制预算必须按元素额度可加", checks, failures);
                }
            }
        }
    }
}

void TestMediaTextAndProgress(int* checks, int* failures) {
    using gw::island_text::ResolveMediaTitle;
    const wchar_t* fallback = L"未知曲目";
    Check(ResolveMediaTitle(L"", fallback) == fallback, "空标题必须回退", checks, failures);
    Check(ResolveMediaTitle(L"   \t\r\n ", fallback) == fallback, "纯空白标题必须回退",
          checks, failures);
    Check(ResolveMediaTitle(L"\u3000\u00A0", fallback) == fallback,
          "全角与不换行空格标题必须回退", checks, failures);
    Check(ResolveMediaTitle(L"\u0001\u0002", fallback) == fallback,
          "纯控制字符标题必须回退", checks, failures);
    Check(ResolveMediaTitle(L"  夜的第七章 - Jay Chou 🎧  ", fallback) ==
              L"夜的第七章 - Jay Chou 🎧",
          "混排标题只裁剪首尾空白并保留 emoji", checks, failures);
    Check(ResolveMediaTitle(L"A\u0001B", fallback) == L"AB",
          "标题中间的控制字符必须剔除", checks, failures);
    Check(ResolveMediaTitle(L"雨下一整晚", fallback) == L"雨下一整晚",
          "CJK 标题必须原样保留", checks, failures);
    Check(ResolveMediaTitle(L"Track   Name", fallback) == L"Track   Name",
          "标题内部空格必须保留", checks, failures);
    Check(ResolveMediaTitle(L"\u2003\u2009", fallback) == fallback,
          "纯 Unicode 空格标题必须回退", checks, failures);
    Check(ResolveMediaTitle(L"A\u200BB", fallback) == L"AB",
          "标题中间零宽空格必须剔除", checks, failures);
    Check(ResolveMediaTitle(L"A\u202EB", fallback) == L"AB",
          "标题中间双向覆盖字符必须剔除", checks, failures);
    const std::wstring family = L"\U0001F468\u200D\U0001F469\u200D\U0001F467";
    Check(ResolveMediaTitle(family, fallback) == family,
          "emoji ZWJ 连写不得被清洗破坏", checks, failures);

    using gw::MediaProgressSemantics;
    using gw::ResolveMediaProgress;
    const MediaProgressSemantics unknown = ResolveMediaProgress(false, true);
    Check(!unknown.track_visible && !unknown.remaining_visible && !unknown.seekable &&
              unknown.live,
          "时长未知时必须隐藏轨道与剩余时间并关闭 seek", checks, failures);
    const MediaProgressSemantics known = ResolveMediaProgress(true, true);
    Check(known.track_visible && known.remaining_visible && known.seekable && !known.live,
          "已知时长且可跳转时轨道与剩余时间可见", checks, failures);
    const MediaProgressSemantics locked = ResolveMediaProgress(true, false);
    Check(locked.track_visible && locked.remaining_visible && !locked.seekable &&
              !locked.live,
          "已知时长但不可跳转时只关闭 seek", checks, failures);
}

void TestStagingGateAndLimit(std::filesystem::path root, int* checks, int* failures) {
    using gw::FileStatusCache;
    Check(gw::ResolveStagingDragGate(FileStatusCache::State::Unknown).allow,
          "未探测路径允许尝试拖出", checks, failures);
    Check(gw::ResolveStagingDragGate(FileStatusCache::State::File).allow,
          "文件路径允许拖出", checks, failures);
    Check(gw::ResolveStagingDragGate(FileStatusCache::State::Folder).allow,
          "文件夹路径允许拖出", checks, failures);
    const gw::StagingDragGate missing =
        gw::ResolveStagingDragGate(FileStatusCache::State::Missing);
    Check(!missing.allow && missing.report_missing,
          "源文件失效必须拒绝拖出并给出提示", checks, failures);

    gw::StagingStore store;
    const std::wstring path = (root / L"staging-limit.txt").wstring();
    store.Load(path);
    for (std::size_t index = 0; index < gw::kMaxStagingItems; ++index) {
        Check(store.Add(L"C:\\Data\\item-" + std::to_wstring(index) + L".txt") ==
                  gw::StagingAddResult::Added,
              "上限内暂存新增成功", checks, failures);
    }
    Check(store.full(), "达到上限后 full 为真", checks, failures);
    Check(store.Add(L"C:\\Data\\overflow.txt") == gw::StagingAddResult::Full,
          "超限新增返回容量已满", checks, failures);
    Check(store.Add(L"C:\\Data\\item-0.txt") == gw::StagingAddResult::Duplicate,
          "满额时重复条目仍返回重复而非容量已满", checks, failures);
    Check(store.items().size() == gw::kMaxStagingItems, "超限不得改变既有条目", checks,
          failures);
    Check(store.Save(), "暂存上限用例保存成功", checks, failures);

    // 既有索引允许超过当前上限：升级不得静默丢弃历史条目
    gw::StagingStore oversized;
    std::vector<std::wstring> many;
    for (int index = 0; index < 30; ++index) {
        many.push_back(L"C:\\Data\\legacy-" + std::to_wstring(index) + L".txt");
    }
    oversized.SetItemsForTest(many);
    const std::wstring legacy_path = (root / L"staging-legacy.txt").wstring();
    oversized.SetPathForTest(legacy_path);
    Check(oversized.Save(), "历史暂存写入成功", checks, failures);
    gw::StagingStore loaded;
    Check(loaded.Load(legacy_path) == gw::store::ReadStatus::Ok, "历史暂存加载成功", checks,
          failures);
    Check(loaded.items().size() == many.size(), "历史暂存条目不得被上限截断", checks,
          failures);
}

void TestResumeAndAdapterPolicies(int* checks, int* failures) {
    for (int mask = 0; mask < 16; ++mask) {
        const bool width = (mask & 1) != 0;
        const bool entrance = (mask & 2) != 0;
        const bool launch = (mask & 4) != 0;
        const bool velocity = (mask & 8) != 0;
        const gw::ResumeSettlement plan =
            gw::ResolveResumeSettlement(width, entrance, launch, velocity);
        Check(plan.snap_width == width && plan.stop_entrance == entrance &&
                  plan.clear_launch == launch && plan.zero_velocity == velocity,
              "唤醒收敛必须逐项映射进行中的瞬态", checks, failures);
        Check(plan.refresh_hover && plan.refresh_model,
              "唤醒后必须按真实指针与目录刷新", checks, failures);
    }
    Check(gw::ResolveResumeSettlement(false, false, false, false) ==
              gw::ResumeSettlement{false, false, false, false, true, true},
          "闲置状态不得产生无意义的瞬态写入", checks, failures);

    using gw::AdapterOutputBinding;
    using gw::SelectPrimaryOutputAdapter;
    Check(SelectPrimaryOutputAdapter(nullptr, 3) == -1, "空绑定表退回系统默认适配器", checks,
          failures);
    const AdapterOutputBinding none[] = {{false, false}, {false, false}};
    Check(SelectPrimaryOutputAdapter(none, 2) == -1, "无桌面输出退回系统默认适配器", checks,
          failures);
    const AdapterOutputBinding primary[] = {{true, false}, {true, true}, {true, false}};
    Check(SelectPrimaryOutputAdapter(primary, 3) == 1, "主屏输出适配器优先", checks, failures);
    const AdapterOutputBinding attached[] = {{false, false}, {true, false}, {true, false}};
    Check(SelectPrimaryOutputAdapter(attached, 3) == 1, "无主屏标记时选首个桌面输出适配器",
          checks, failures);
    const AdapterOutputBinding ghost_primary[] = {{true, false}, {false, true}, {true, false}};
    Check(SelectPrimaryOutputAdapter(ghost_primary, 3) == 0,
          "不可附加的主屏标记不得压过可用适配器", checks, failures);
    const AdapterOutputBinding two_primary[] = {{true, true}, {true, true}};
    Check(SelectPrimaryOutputAdapter(two_primary, 2) == 0, "多主屏标记取首个", checks,
          failures);
}

}  // namespace

void RunP3AcceptanceTests(const std::filesystem::path& root, int* checks, int* failures) {
    const int before = *checks;
    TestThemeMatrix(checks, failures);
    TestLayoutDpiHitMatrix(checks, failures);
    TestFocusScrollFollow(checks, failures);
    TestDockPreviewMatrix(checks, failures);
    TestDrawCallBudget(checks, failures);
    TestMediaTextAndProgress(checks, failures);
    TestStagingGateAndLimit(root, checks, failures);
    TestResumeAndAdapterPolicies(checks, failures);
    std::cout << "P3 acceptance checks=" << (*checks - before) << "\n";
}

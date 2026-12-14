#include "ui/core/theme.h"

#include "platform/win_util.h"

#include <d2d1helper.h>
#include <windows.h>

namespace gw {
namespace {

D2D1_COLOR_F Rgba(float r, float g, float b, float a) {
    return D2D1::ColorF(r, g, b, a);
}

}  // namespace

Palette MakePalette(Theme theme) {
    Palette p{};
    // 任务栏与所有浮层统一为无色中性玻璃：只保留明度与透明度。
    // 浅色外观提高透光率，深色外观加深玻璃；文字始终为冷白高对比。
    if (theme == Theme::Light) {
        p.glass = Rgba(18.0f / 255.0f, 18.0f / 255.0f, 20.0f / 255.0f, 0.44f);
        p.glass_border = Rgba(1.0f, 1.0f, 1.0f, 0.22f);
        p.glass_top_hairline = Rgba(1.0f, 1.0f, 1.0f, 0.12f);
        p.hover = Rgba(1.0f, 1.0f, 1.0f, 0.10f);
        p.pressed = Rgba(1.0f, 1.0f, 1.0f, 0.20f);
        p.selected = Rgba(1.0f, 1.0f, 1.0f, 0.16f);
    } else {
        p.glass = Rgba(8.0f / 255.0f, 8.0f / 255.0f, 10.0f / 255.0f, 0.50f);
        p.glass_border = Rgba(1.0f, 1.0f, 1.0f, 0.18f);
        p.glass_top_hairline = Rgba(1.0f, 1.0f, 1.0f, 0.10f);
        p.hover = Rgba(1.0f, 1.0f, 1.0f, 0.10f);
        p.pressed = Rgba(1.0f, 1.0f, 1.0f, 0.20f);
        p.selected = Rgba(1.0f, 1.0f, 1.0f, 0.16f);
    }
    p.text_primary = Rgba(245.0f / 255.0f, 245.0f / 255.0f, 245.0f / 255.0f, 1.0f);
    p.text_secondary = Rgba(196.0f / 255.0f, 196.0f / 255.0f, 196.0f / 255.0f, 1.0f);
    p.text_tertiary = Rgba(142.0f / 255.0f, 142.0f / 255.0f, 142.0f / 255.0f, 1.0f);
    p.danger = Rgba(255.0f / 255.0f, 138.0f / 255.0f, 138.0f / 255.0f, 1.0f);
    p.success = Rgba(98.0f / 255.0f, 214.0f / 255.0f, 180.0f / 255.0f, 1.0f);
    return p;
}

IslandPalette MakeIslandPalette(Theme theme) {
    const Palette palette = MakePalette(theme);
    IslandPalette island{};
    island.glass = palette.glass;
    island.border = palette.glass_border;
    island.specular = palette.glass_top_hairline;
    island.fill = palette.hover;
    island.fill_strong = palette.selected;
    island.text_primary = palette.text_primary;
    island.text_secondary = palette.text_secondary;
    island.text_tertiary = palette.text_tertiary;
    island.separator = palette.glass_border;
    island.danger = palette.danger;
    island.success = palette.success;
    return island;
}

Theme DetectSystemTheme() {
    DWORD light = 0;
    DWORD size = sizeof(light);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &light,
        &size);
    if (status == ERROR_SUCCESS) {
        return light ? Theme::Light : Theme::Dark;
    }
    return Theme::Dark;
}

}  // namespace gw

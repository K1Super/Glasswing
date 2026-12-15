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
    // 无染色透明玻璃：任务栏与灵动岛不铺任何底色，只由发丝边与顶部受光定义形状；
    // 1/255 的中性暗面肉眼不可见，桌面与动态内容由合成器逐像素实时透出。
    p.glass = Rgba(0.0f, 0.0f, 0.0f, 1.0f / 255.0f);
    // 菜单与提示的内容密度更高，使用同一语义下更高遮盖的一档保证可读。
    if (theme == Theme::Light) {
        p.glass_overlay = Rgba(16.0f / 255.0f, 16.0f / 255.0f, 16.0f / 255.0f, 0.46f);
        p.glass_border = Rgba(1.0f, 1.0f, 1.0f, 0.30f);
        p.glass_top_hairline = Rgba(1.0f, 1.0f, 1.0f, 0.20f);
        p.hover = Rgba(1.0f, 1.0f, 1.0f, 0.10f);
        p.pressed = Rgba(1.0f, 1.0f, 1.0f, 0.20f);
        p.selected = Rgba(1.0f, 1.0f, 1.0f, 0.16f);
    } else {
        p.glass_overlay = Rgba(12.0f / 255.0f, 12.0f / 255.0f, 12.0f / 255.0f, 0.52f);
        p.glass_border = Rgba(1.0f, 1.0f, 1.0f, 0.24f);
        p.glass_top_hairline = Rgba(1.0f, 1.0f, 1.0f, 0.16f);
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
    // 灵动岛要浮在任意应用窗口之上：极淡中性烟灰让圆角表面始终可辨识，
    // 三通道相等，仍然不携带任何色相。
    island.surface = theme == Theme::Light
                         ? Rgba(10.0f / 255.0f, 10.0f / 255.0f, 10.0f / 255.0f, 0.30f)
                         : Rgba(8.0f / 255.0f, 8.0f / 255.0f, 8.0f / 255.0f, 0.36f);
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

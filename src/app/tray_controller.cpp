#include "app/tray_controller.h"

#include "app/app.h"
#include "app/app_constants.h"
#include "app/language_menu.h"
#include "app/theme_menu.h"
#include "base/i18n/language.h"
#include "base/i18n/strings.h"
#include "base/log.h"
#include "base/messages.h"
#include "platform/shell/autostart.h"
#include "ui/core/theme/theme.h"

#include <gdiplus.h>
#include <shellapi.h>

namespace gw {
namespace {

HICON CreateBrandIcon(int size) {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) {
        return nullptr;
    }
    HICON icon = nullptr;
    {
        Gdiplus::Bitmap bitmap(size, size, PixelFormat32bppARGB);
        Gdiplus::Graphics graphics(&bitmap);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        graphics.Clear(Gdiplus::Color(0, 0, 0, 0));
        const float scale = static_cast<float>(size) / 128.0f;
        auto point = [scale](float x, float y) {
            return Gdiplus::PointF(x * scale, y * scale);
        };
        Gdiplus::GraphicsPath wings;
        wings.SetFillMode(Gdiplus::FillModeWinding);
        auto add_wing = [&](bool upper, bool mirrored) {
            const float mirror = mirrored ? -1.0f : 1.0f;
            const float shift = mirrored ? 128.0f : 0.0f;
            auto at = [&](float x, float y) { return point(shift + mirror * x, y); };
            wings.StartFigure();
            if (upper) {
                wings.AddBezier(at(61, 45), at(46, 34), at(28, 20), at(11, 11));
                wings.AddBezier(at(11, 11), at(8.5f, 9.5f), at(6.5f, 12), at(7.5f, 15));
                wings.AddBezier(at(7.5f, 15), at(10.5f, 26), at(15, 38), at(22, 48));
                wings.AddBezier(at(22, 48), at(30, 57), at(43, 61), at(53, 58));
                wings.AddBezier(at(53, 58), at(57.5f, 56.5f), at(59.5f, 51), at(60, 45));
            } else {
                wings.AddBezier(at(59, 61), at(48, 60.5f), at(37, 65), at(30, 72));
                wings.AddBezier(at(30, 72), at(23, 79), at(21, 90), at(27, 99));
                wings.AddBezier(at(27, 99), at(33, 107), at(45, 107), at(53, 100));
                wings.AddBezier(at(53, 100), at(58, 94), at(60, 86), at(60, 78));
                wings.AddBezier(at(60, 78), at(60.3f, 72), at(60.2f, 66), at(59, 61));
            }
            wings.CloseFigure();
        };
        add_wing(true, false);
        add_wing(false, false);
        add_wing(true, true);
        add_wing(false, true);

        Gdiplus::GraphicsPath body;
        body.StartFigure();
        body.AddBezier(point(60.4f, 40), point(60.4f, 35), point(61.8f, 32), point(64, 32));
        body.AddBezier(point(64, 32), point(66.2f, 32), point(67.6f, 35), point(67.6f, 40));
        body.AddBezier(point(67.6f, 40), point(67.6f, 52), point(66.4f, 76), point(64, 96));
        body.AddBezier(point(64, 96), point(61.6f, 76), point(60.4f, 52), point(60.4f, 40));
        body.CloseFigure();

        Gdiplus::LinearGradientBrush brush(point(64, 0), point(64, 128),
                                           Gdiplus::Color(255, 56, 214, 255),
                                           Gdiplus::Color(255, 255, 123, 200));
        Gdiplus::Color colors[4] = {
            Gdiplus::Color(255, 56, 214, 255),
            Gdiplus::Color(255, 108, 125, 255),
            Gdiplus::Color(255, 184, 108, 255),
            Gdiplus::Color(255, 255, 123, 200),
        };
        Gdiplus::REAL positions[4] = {0.0f, 0.35f, 0.68f, 1.0f};
        brush.SetInterpolationColors(colors, positions, 4);
        graphics.FillPath(&brush, &wings);
        graphics.FillPath(&brush, &body);
        bitmap.GetHICON(&icon);
    }
    Gdiplus::GdiplusShutdown(token);
    return icon;
}

}  // namespace

TrayController::TrayController(AppHostServices& services) : services_(services) {}

TrayController::~TrayController() = default;

void TrayController::Add() {
    if (tray_added_ || *services_.host == nullptr) {
        return;
    }
    if (tray_icon_ == nullptr) {
        tray_icon_ = CreateBrandIcon(32);
        if (tray_icon_ == nullptr) {
            tray_icon_ = CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
        }
    }
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = *services_.host;
    data.uID = kTrayIconId;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.uCallbackMessage = msg::kTrayCallback;
    data.hIcon = tray_icon_;
    wcscpy_s(data.szTip, kAppName);
    tray_added_ = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    if (!tray_added_) {
        Log::Warn("托盘图标添加失败");
    }
}

void TrayController::Remove() {
    if (tray_added_ && *services_.host != nullptr) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = *services_.host;
        data.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &data);
        tray_added_ = false;
    }
    if (tray_icon_ != nullptr) {
        DestroyIcon(tray_icon_);
        tray_icon_ = nullptr;
    }
}

void TrayController::OnTaskbarCreated() {
    // 资源管理器重启后托盘图标会消失，需要重新注册。
    tray_added_ = false;
    Add();
}

int TrayController::BuildMenu() {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return 0;
    }
    AppendMenuW(menu, MF_STRING | (services_.preferences->island_visible ? MF_CHECKED : 0),
                kTrayCommandIsland, i18n::Text(i18n::StringId::TrayShowIsland));
    AppendMenuW(menu, MF_STRING | (services_.preferences->dock_visible ? MF_CHECKED : 0),
                kTrayCommandDock, i18n::Text(i18n::StringId::TrayShowDock));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    // 主题入口只保留托盘一层：用户右键托盘即可在四套主题间切换。
    HMENU themes = CreatePopupMenu();
    if (themes != nullptr) {
        for (const ThemeMenuEntry& entry : kThemeMenuEntries) {
            AppendMenuW(themes, MF_STRING, entry.command, i18n::Text(entry.label));
        }
        // 主题命令 ID 连续覆盖全部主题项：单选范围直接取映射表首尾。
        const int selected = ThemeCommandForKind(services_.appearance());
        CheckMenuRadioItem(themes, kThemeMenuCommandFirst, kThemeMenuCommandLast, selected,
                           MF_BYCOMMAND);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(themes),
                    i18n::Text(i18n::StringId::TraySwitchTheme));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    // 语言入口：标签全部来自词条表，切换后下次打开即按新语言呈现
    HMENU languages = CreatePopupMenu();
    if (languages != nullptr) {
        for (const LanguageMenuEntry& entry : kLanguageMenuEntries) {
            AppendMenuW(languages, MF_STRING, entry.command, i18n::Text(entry.label));
        }
        const i18n::LanguagePreference current =
            i18n::ParseLanguagePreference(services_.preferences->language);
        CheckMenuRadioItem(languages, kLanguageMenuCommandFirst, kLanguageMenuCommandLast,
                           LanguageCommandForPreference(current), MF_BYCOMMAND);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(languages),
                    i18n::Text(i18n::StringId::TrayLanguage));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(menu, MF_STRING | (autostart::IsEnabled() ? MF_CHECKED : 0),
                kTrayCommandAutostart, i18n::Text(i18n::StringId::TrayAutostart));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayCommandExit, i18n::Text(i18n::StringId::TrayExit));
    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(*services_.host);
    const int command = TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, cursor.x, cursor.y, *services_.host,
        nullptr);
    DestroyMenu(menu);
    PostMessageW(*services_.host, WM_NULL, 0, 0);
    return command;
}

}  // namespace gw

#include "app/tray_controller.h"

#include "app/app.h"
#include "app/app_constants.h"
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

TrayController::TrayController(App& owner) : owner_(owner) {}

TrayController::~TrayController() = default;

void TrayController::Add() {
    if (tray_added_ || owner_.host_ == nullptr) {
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
    data.hWnd = owner_.host_;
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
    if (tray_added_ && owner_.host_ != nullptr) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = owner_.host_;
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
    AppendMenuW(menu, MF_STRING | (owner_.preferences_.island_visible ? MF_CHECKED : 0),
                kTrayCommandIsland, L"显示灵动岛");
    AppendMenuW(menu, MF_STRING | (owner_.preferences_.dock_visible ? MF_CHECKED : 0),
                kTrayCommandDock, L"显示任务栏");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    // 主题入口只保留托盘一层：用户右键托盘即可在四套主题间切换。
    HMENU themes = CreatePopupMenu();
    if (themes != nullptr) {
        AppendMenuW(themes, MF_STRING, kTrayCommandThemeGlass, L"光感");
        AppendMenuW(themes, MF_STRING, kTrayCommandThemeFrost, L"磨砂");
        AppendMenuW(themes, MF_STRING, kTrayCommandThemeReflection, L"浮影");
        AppendMenuW(themes, MF_STRING, kTrayCommandThemeAdaptive, L"自适应");
        int selected = kTrayCommandThemeAdaptive;
        const ThemeKind appearance = owner_.Appearance();
        if (appearance == ThemeKind::Glass) {
            selected = kTrayCommandThemeGlass;
        } else if (appearance == ThemeKind::Frost) {
            selected = kTrayCommandThemeFrost;
        } else if (appearance == ThemeKind::Reflection) {
            selected = kTrayCommandThemeReflection;
        }
        CheckMenuRadioItem(themes, kTrayCommandThemeGlass, kTrayCommandThemeAdaptive,
                           selected, MF_BYCOMMAND);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(themes), L"切换主题");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(menu, MF_STRING | (autostart::IsEnabled() ? MF_CHECKED : 0),
                kTrayCommandAutostart, L"开机自启");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayCommandExit, L"退出 Glasswing");
    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(owner_.host_);
    const int command = TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, cursor.x, cursor.y, owner_.host_,
        nullptr);
    DestroyMenu(menu);
    PostMessageW(owner_.host_, WM_NULL, 0, 0);
    return command;
}

}  // namespace gw

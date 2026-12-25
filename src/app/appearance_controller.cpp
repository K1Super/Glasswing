#include "app/appearance_controller.h"

#include "platform/storage/preferences.h"
#include "ui/island/island_window.h"
#include "ui/taskbar/dock/dock_window.h"

#include <windows.h>

namespace gw {

AppearanceController::AppearanceController(AppHostServices& services) : services_(services) {}

void AppearanceController::Initialize(ThemeKind kind) {
    kind_ = kind;
    system_tone_ = DetectSystemTone();
    applied_ = false;
}

void AppearanceController::SetThemeKind(ThemeKind kind) {
    kind_ = kind;
    services_.preferences->appearance = ThemePreferenceValue(kind);
    Apply(true, true);
}

void AppearanceController::Apply(bool force, bool animate) {
    const Tone next = DetectSystemTone();
    if (!force && applied_ && next == system_tone_) {
        return;
    }
    system_tone_ = next;
    applied_ = true;
    // 窗口内部按表面角色解析全部令牌，应用层只负责把主题与系统色调送下去。
    if (services_.dock != nullptr) {
        services_.dock->SetAppearance(kind_, system_tone_, animate);
    }
    if (services_.island != nullptr) {
        services_.island->SetAppearance(kind_, system_tone_, animate);
    }
}

void AppearanceController::OnSystemSettingsChanged(const wchar_t* area) {
    if (area == nullptr || lstrcmpiW(area, L"ImmersiveColorSet") == 0 ||
        lstrcmpiW(area, L"HighContrast") == 0 || lstrcmpiW(area, L"Accessibility") == 0) {
        Apply(true);
    }
}

void AppearanceController::OnDisplayChanged() {
    Apply(true, false);
}

void AppearanceController::OnResume() {
    Apply(true, false);
}

void AppearanceController::OnSessionChanged() {
    Apply(true, false);
}

}  // namespace gw

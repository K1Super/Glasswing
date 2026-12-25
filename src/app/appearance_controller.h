#pragma once

#include "app/host_services.h"
#include "ui/core/theme/theme.h"

namespace gw {

// 主题下发唯一入口：四套静态主题只按（主题、系统色调、表面角色）解析，
// 这里持有当前主题、感知系统色调，并把主题下发给任务栏与灵动岛。
// 由 App 直接调用，不经 host_services 回调。
class AppearanceController {
public:
    explicit AppearanceController(AppHostServices& services);

    AppearanceController(const AppearanceController&) = delete;
    AppearanceController& operator=(const AppearanceController&) = delete;

    ThemeKind kind() const { return kind_; }
    // 当前系统色调：窗口在构造期按（主题、色调、表面角色）解析首帧令牌。
    Tone system_tone() const { return system_tone_; }
    // 启动期初始化：只登记主题与系统色调，首帧令牌由窗口按当前主题解析。
    void Initialize(ThemeKind kind);
    void SetThemeKind(ThemeKind kind);
    void Apply(bool force, bool animate = true);
    // 系统设置、显示配置与会话变化都只重新下发主题。
    void OnSystemSettingsChanged(const wchar_t* area);
    void OnDisplayChanged();
    void OnResume();
    void OnSessionChanged();

private:
    AppHostServices& services_;
    ThemeKind kind_{ThemeKind::Glass};
    Tone system_tone_{Tone::Dark};
    bool applied_{false};
};

}  // namespace gw

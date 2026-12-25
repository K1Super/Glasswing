#pragma once

#include "ui/core/window/composited_window.h"
#include "ui/core/theme/theme.h"

#include <string>

namespace gw {

// 图标名称提示：恒定尺寸纯淡入，与任务栏共用同一玻璃材质，不参与命中测试。
class TooltipWindow : public CompositedWindow {
public:
    TooltipWindow(Graphics& graphics, ThemeKind kind, Tone system_tone);

    bool CreateInstance();
    void ShowTip(const std::wstring& text, const RECT& anchor_screen, HMONITOR monitor);
    void HideTip();

protected:
    bool HitTest(POINT) const override { return false; }
    void Draw(Painter& painter, float width_dip, float height_dip) override;
    FrameSceneKind frame_scene_kind() const override { return FrameSceneKind::Tooltip; }
    void OnThemeApplied(const ThemeTokens& tokens) override;

private:
    Palette palette_{};
    std::wstring text_;
};

}  // namespace gw

#pragma once

// 场景判定辅助自由函数：无状态，仅依赖主题契约与 Windows SDK。
#include "ui/core/theme/theme.h"

#include <cstdint>

namespace gw::app_support {

// 环境光环带厚度按 DPI 换算：10dip 在 150% 缩放下仍保持同样的物理宽度。
int RingPixels(unsigned dpi);

// 自适应与浮影都需要环境光：前者决定材质遮盖，后者决定无背板任务栏的墨色。
bool UsesSceneSample(ThemeKind kind);

// 输入空闲判定：手柄、远程桌面等无法通过 GetLastInputInfo 感知的来源
// 一律按活跃处理，宁可多采一次也不漏采。
bool SystemInputIdle(uint64_t now_ms);

}  // namespace gw::app_support

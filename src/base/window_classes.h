#pragma once

namespace gw {

// 顶层窗口类名：跨窗口、目录与单实例识别共用，不随主题变化。
inline constexpr wchar_t kDockClass[] = L"GlasswingDock";
inline constexpr wchar_t kIslandClass[] = L"GlasswingIsland";
inline constexpr wchar_t kTooltipClass[] = L"GlasswingTooltip";
inline constexpr wchar_t kMenuClass[] = L"GlasswingMenu";
inline constexpr wchar_t kPreviewClass[] = L"GlasswingPreview";
inline constexpr wchar_t kPreviewThumbClass[] = L"GlasswingPreviewThumb";
inline constexpr wchar_t kHostClass[] = L"GlasswingHost";

}  // namespace gw

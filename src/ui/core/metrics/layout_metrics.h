#pragma once

// 布局度量单一来源：窗口、面板与浮层的间距、尺寸与位置常量集中在此，
// theme.h 只保留语义令牌与调色板。新增布局常量必须落在本头文件内。
namespace gw::metric {

// 浮层窗口四周保留的抗锯齿边距，玻璃只覆盖内层圆角区域。
constexpr float kWindowPad = 4.0f;

constexpr float kDockHeight = 48.0f;
constexpr float kDockRadius = 22.0f;
constexpr float kDockBottomGap = 60.0f;
constexpr float kDockSideMargin = 24.0f;
constexpr float kDockPadX = 8.0f;
constexpr float kBrandCell = 40.0f;
constexpr float kAppCell = 40.0f;
constexpr float kAppIcon = 28.0f;
constexpr float kAppIconRadius = 7.0f;
constexpr float kCellGap = 2.0f;

constexpr float kTooltipHeight = 26.0f;
constexpr float kTooltipRadius = 8.0f;
constexpr float kTooltipGap = 8.0f;
constexpr float kTooltipPadX = 10.0f;

constexpr float kMenuWidth = 220.0f;
constexpr float kMenuRadius = 10.0f;
constexpr float kMenuItemHeight = 30.0f;
constexpr float kMenuPad = 6.0f;
constexpr float kMenuSeparatorHeight = 7.0f;

// 窗口预览：一个窗口一张紧凑卡片，标题行在上、缩略图占满其余面积。
constexpr float kPreviewPad = 6.0f;
constexpr float kPreviewRadius = 12.0f;
constexpr float kPreviewCardWidth = 192.0f;
constexpr float kPreviewWellHeight = 112.0f;
constexpr float kPreviewTitleHeight = 24.0f;
constexpr float kPreviewTitleIcon = 14.0f;
constexpr float kPreviewTitleIconInset = 4.0f;
constexpr float kPreviewTitleIconGap = 6.0f;
constexpr float kPreviewTitleIconRadius = 3.5f;
constexpr float kPreviewTitleGap = 4.0f;
constexpr float kPreviewCardGap = 6.0f;
constexpr float kPreviewDockGap = 12.0f;
constexpr float kPreviewScreenMargin = 24.0f;
constexpr float kPreviewCloseHit = 26.0f;
constexpr float kPreviewCloseGlyph = 9.0f;
// 与原生任务栏一致：同屏最多四张缩略图，更多窗口用滚轮横向查看
constexpr int kPreviewMaxVisible = 4;

constexpr float kIslandCompactW = 156.0f;
constexpr float kIslandCompactH = 36.0f;
constexpr float kIslandCompactRadius = 18.0f;
constexpr float kIslandPeekW = 332.0f;
constexpr float kIslandPeekH = 58.0f;
constexpr float kIslandPeekRadius = 22.0f;
constexpr float kIslandExpandedW = 400.0f;
constexpr float kIslandExpandedH = 304.0f;
constexpr float kIslandExpandedRadius = 26.0f;
constexpr float kIslandTop = 10.0f;
constexpr float kIslandPad = 14.0f;

// 灵动岛交互与壳体几何：拖出判定、悬停抖动、自动隐藏边缘条与长曲目轮播行程
constexpr float kIslandDragThresholdDip = 6.0f;
constexpr float kIslandDragOutTravelDip = 12.0f;
constexpr float kIslandDragOutOutsideExtraDip = 24.0f;
constexpr float kIslandHoverJitterDip = 3.0f;
constexpr float kIslandDockStripDip = 8.0f;
constexpr float kIslandMarqueeSpeedDipPerSecond = 26.0f;
constexpr float kIslandMarqueeGapDip = 28.0f;

}  // namespace gw::metric

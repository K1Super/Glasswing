// 布局度量头文件的守护翻译单元：常量全部为 constexpr，仅用于把该目录纳入分层门禁。
#include "ui/core/metrics/layout_metrics.h"

namespace gw::metric {

static_assert(kWindowPad >= 0.0f, "窗口抗锯齿边距不得为负");
static_assert(kDockHeight > 0.0f, "任务栏高度必须为正值");
static_assert(kIslandCompactW > 0.0f, "灵动岛胶囊宽度必须为正值");
static_assert(kPreviewMaxVisible > 0, "预览同屏上限必须为正值");

}  // namespace gw::metric

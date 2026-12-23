#include "ui/core/window/frame_driver.h"

namespace gw {

bool ShouldContinueFrame(const FrameScene& scene, double now) {
    // 隐藏窗口不保留任何周期唤醒：帧循环只服务屏幕上的内容
    (void)now;
    if (!scene.visible) {
        return false;
    }
    // 覆盖动画、主题过渡、内容自驱、未兑现脏标记、待提交几何与时间线收尾
    return scene.reveal_active || scene.slide_active || scene.theme_transition ||
           scene.content_animation || scene.dirty_pending || scene.bounds_pending ||
           scene.exit_pending;
}

}  // namespace gw

#include "ui/core/motion/hover_fade.h"

#include "ui/core/motion/motion.h"

namespace gw {

void HoverFade::Set(int id) {
    if (id == current_) {
        return;
    }
    if (id == previous_) {
        // 回到淡出中的对象：两侧渐变互换，从当前程度接续
        const float alpha = current_alpha_;
        current_alpha_ = previous_alpha_;
        previous_alpha_ = alpha;
        previous_ = current_;
    } else {
        // 悬停转移到新对象，上一个对象转入淡出
        previous_ = current_;
        previous_alpha_ = current_alpha_;
        current_alpha_ = 0.0f;
    }
    current_ = id;
}

bool HoverFade::Step(float delta_seconds) {
    bool busy = motion::SettleTo(current_alpha_, current_ < 0 ? 0.0f : 1.0f, delta_seconds);
    if (previous_ >= 0) {
        if (motion::SettleTo(previous_alpha_, 0.0f, delta_seconds)) {
            busy = true;
        } else {
            previous_ = -1;
        }
    }
    return busy;
}

float HoverFade::Alpha(int id) const {
    if (id == current_) {
        return current_alpha_;
    }
    return id == previous_ ? previous_alpha_ : 0.0f;
}

void HoverFade::Reset() {
    current_ = -1;
    current_alpha_ = 0.0f;
    previous_ = -1;
    previous_alpha_ = 0.0f;
}

bool HoverFade::moving() const {
    return current_alpha_ != (current_ < 0 ? 0.0f : 1.0f) || previous_ >= 0;
}

}  // namespace gw

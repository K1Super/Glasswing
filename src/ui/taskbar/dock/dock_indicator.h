#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace gw {

// 运行指示线的视觉运动：presence 控制线的出现与消失，level 控制从短横线
// 到前台完整横线的生长。两者都连续推进，应用启动、关闭与激活切换都不产生跳变。
class DockIndicator {
public:
    struct Level {
        float presence{0.0f};
        float level{0.0f};
    };

    // 每个图标的指示目标：运行决定线的存在，前台激活与悬停共同决定生长程度
    struct Target {
        bool running{false};
        bool active{false};
        float hover{0.0f};
    };

    // 视觉状态按稳定键迁移：重排或后台快照重建后指示线不会跳到相邻图标
    void Remap(const std::vector<std::wstring>& old_keys,
               const std::vector<std::wstring>& new_keys);
    // 推进一帧，返回是否仍在变化；animate 为 false 时直接收敛到目标
    bool Step(const std::vector<Target>& targets, float delta_seconds, bool animate);
    // 指定图标的当前视觉程度，越界返回无指示
    Level At(size_t index) const;

private:
    std::vector<Level> levels_;
};

}  // namespace gw

#pragma once

// 显示适配器绑定策略：D3D 设备应创建在驱动主显示输出的适配器上，
// 混合显卡切换后不沿用旧适配器。绑定表由 DXGI 枚举结果填充，本函数只做纯选择：
// 优先主屏输出所在适配器，其次任一桌面输出适配器，最后退回系统默认适配器（-1）。
namespace gw {

struct AdapterOutputBinding {
    bool attached{false};
    bool primary{false};

    bool operator==(const AdapterOutputBinding& other) const = default;
};

inline int SelectPrimaryOutputAdapter(const AdapterOutputBinding* bindings, int count) {
    if (bindings == nullptr || count <= 0) {
        return -1;
    }
    int attached = -1;
    for (int index = 0; index < count; ++index) {
        if (bindings[index].primary && bindings[index].attached) {
            return index;
        }
        if (bindings[index].attached && attached < 0) {
            attached = index;
        }
    }
    return attached;
}

}  // namespace gw

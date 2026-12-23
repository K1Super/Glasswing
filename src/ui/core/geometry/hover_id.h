#pragma once

namespace gw {

// 命中对象类别：悬停、按压与拖拽插入点统一用强类型键表达，禁止裸 int 语义。
enum class HoverKind { None, DockIcon, IslandSignal, IslandTab, IslandRow, PreviewCard };

// 命中键：kind 为对象类别，index 为该类别内的稳定序号；None 表示无命中。
struct HoverId {
    HoverKind kind{HoverKind::None};
    int index{-1};

    static constexpr HoverId None() { return {}; }
    constexpr bool valid() const { return kind != HoverKind::None && index >= 0; }

    friend constexpr bool operator==(HoverId left, HoverId right) {
        return left.kind == right.kind && left.index == right.index;
    }
    friend constexpr bool operator!=(HoverId left, HoverId right) { return !(left == right); }
};

}  // namespace gw

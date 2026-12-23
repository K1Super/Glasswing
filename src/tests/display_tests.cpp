#include "ui/core/render/painter_cache_policy.h"
#include "ui/core/composition/surface_policy.h"
#include "ui/core/theme/theme.h"
#include "ui/island/island_layout.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <iterator>

struct DisplayTestSummary {
    int checks{0};
    int failures{0};
};

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cout << "FAIL: " << message << "\n";
    }
}

int ScaledPixels(float dip, unsigned dpi) {
    const float scale = static_cast<float>(dpi) / 96.0f;
    return std::max(1, static_cast<int>(std::lround(dip * scale)));
}

void TestSurfaceCapacityPolicy() {
    using namespace gw;
    const SurfaceExtent compact{205, 55};
    const SurfaceExtent envelope{510, 390};
    const SurfaceExtent resolved = ResolveSurfaceCapacity(compact, envelope);
    Check(resolved.width == envelope.width && resolved.height == envelope.height,
          "动画包络容量覆盖收起态需求并采用包络尺寸");
    const SurfaceExtent oversized{640, 420};
    const SurfaceExtent enlarged = ResolveSurfaceCapacity(oversized, envelope);
    Check(enlarged.width == oversized.width && enlarged.height == oversized.height,
          "超出包络的需求尺寸优先于预算");
    const SurfaceExtent empty = ResolveSurfaceCapacity(SurfaceExtent{0, 0}, SurfaceExtent{0, 0});
    Check(empty.width == 1 && empty.height == 1, "零尺寸容量收敛为 1 像素");

    Check(SurfaceCovers(SurfaceExtent{510, 390}, SurfaceExtent{510, 390}),
          "相同容量满足覆盖判定");
    Check(!SurfaceCovers(SurfaceExtent{509, 390}, SurfaceExtent{510, 390}),
          "宽度不足不满足覆盖判定");
    Check(!SurfaceCovers(SurfaceExtent{510, 389}, SurfaceExtent{510, 390}),
          "高度不足不满足覆盖判定");
}

void TestSurfaceOffsetMapping() {
    using namespace gw;
    const int atlas_offsets[] = {0, 1, 393, 513, 1023};
    const unsigned dpis[] = {96, 120, 144, 168, 192, 225, 240, 288};
    for (const unsigned dpi : dpis) {
        const float scale = static_cast<float>(dpi) / 96.0f;
        for (const int offset : atlas_offsets) {
            const float dip = SurfaceOffsetToDip(offset, dpi);
            // 折算回设备像素后必须精确落回图集偏移位置，避免偏出图块被裁切
            Check(std::fabs(dip * scale - static_cast<float>(offset)) < 0.01f,
                  "图集偏移按 DPI 折算为 DIP 后仍落在正确像素位置");
        }
    }
    Check(SurfaceOffsetToDip(513, 96) == 513.0f, "96 DPI 下像素偏移与 DIP 相等");
    Check(std::fabs(SurfaceOffsetToDip(513, 120) - 410.4f) < 0.01f,
          "120 DPI 下图集像素偏移折算为 DIP");
    Check(SurfaceOffsetToDip(393, 0) == 393.0f, "无效 DPI 按 96 兜底折算");
}

void TestIslandSurfaceEnvelope() {
    using namespace gw;
    const IslandMetrics compact = MetricsFor(IslandState::Compact);
    const IslandMetrics peek = MetricsFor(IslandState::Peek);
    const IslandMetrics expanded = MetricsFor(IslandState::Expanded);
    const IslandMetrics envelope = IslandSurfaceEnvelope();
    Check(envelope.width >= compact.width && envelope.width >= peek.width &&
              envelope.width >= expanded.width,
          "面积包络宽度覆盖三态最大宽度");
    Check(envelope.height >= compact.height && envelope.height >= peek.height &&
              envelope.height >= expanded.height,
          "面积包络高度覆盖三态最大高度");
    Check(envelope.width == expanded.width && envelope.height == expanded.height,
          "展开态为三态包络上界");
}

void TestSurfaceCapacityAcrossDpiAndMorph() {
    using namespace gw;
    const unsigned dpis[] = {96, 120, 144, 168, 192, 225, 240, 288};
    const IslandMetrics compact = MetricsFor(IslandState::Compact);
    const IslandMetrics peek = MetricsFor(IslandState::Peek);
    const IslandMetrics expanded = MetricsFor(IslandState::Expanded);
    const IslandMetrics envelope = IslandSurfaceEnvelope();
    const float pad_total = metric::kWindowPad * 2.0f;

    for (const unsigned dpi : dpis) {
        const SurfaceExtent budget{
            ScaledPixels(envelope.width + pad_total, dpi),
            ScaledPixels(envelope.height + pad_total, dpi)};
        SurfaceExtent allocated{0, 0};
        int allocations = 0;
        const auto ensure = [&](const SurfaceExtent& required) {
            const SurfaceExtent capacity = ResolveSurfaceCapacity(required, budget);
            if (!SurfaceCovers(allocated, capacity)) {
                allocated = capacity;
                ++allocations;
            }
        };

        // 模拟 收起→速览→展开→速览→收起 的完整形变序列
        const IslandMetrics path[] = {compact, peek, expanded, peek, compact};
        for (size_t leg = 0; leg + 1 < std::size(path); ++leg) {
            for (int step = 0; step <= 16; ++step) {
                const float t = static_cast<float>(step) / 16.0f;
                const IslandMetrics metrics = InterpolateMetrics(path[leg], path[leg + 1], t);
                ensure(SurfaceExtent{ScaledPixels(metrics.width + pad_total, dpi),
                                     ScaledPixels(metrics.height + pad_total, dpi)});
            }
        }
        Check(allocations == 1, "任意 DPI 下完整形变序列只分配一次合成表面");
        Check(allocated.width == budget.width && allocated.height == budget.height,
              "首次分配即覆盖动画包络容量");

        // 对照：不传包络预算时逐帧增长会触发多次重建，说明容量预算的必要性
        SurfaceExtent unbounded{0, 0};
        int unbounded_allocations = 0;
        for (int step = 0; step <= 16; ++step) {
            const float t = static_cast<float>(step) / 16.0f;
            const IslandMetrics metrics = InterpolateMetrics(compact, expanded, t);
            const SurfaceExtent required{ScaledPixels(metrics.width + pad_total, dpi),
                                         ScaledPixels(metrics.height + pad_total, dpi)};
            if (!SurfaceCovers(unbounded, required)) {
                unbounded = required;
                ++unbounded_allocations;
            }
        }
        Check(unbounded_allocations > 1, "无预算的逐帧增长会多次重建表面");
    }
}

void TestPainterCachePolicy() {
    using namespace gw;
    Check(PainterCacheRequiresReset(false, 0, 1), "首次绑定必须清空未建立的缓存");
    Check(!PainterCacheRequiresReset(true, 1, 1), "同一设备代际内复用绘制缓存");
    Check(PainterCacheRequiresReset(true, 1, 2), "设备代际变化时失效绘制缓存");
    Check(!PainterCacheRequiresReset(true, 0, 0), "零代际在已绑定时保持缓存");

    int resets = 0;
    bool bound = false;
    std::uint64_t cached = 0;
    for (int frame = 0; frame < 120; ++frame) {
        if (PainterCacheRequiresReset(bound, cached, 7)) {
            ++resets;
            bound = true;
            cached = 7;
        }
    }
    Check(resets == 1, "连续 120 帧同设备只清空一次绘制缓存");
}

}  // namespace

DisplayTestSummary RunDisplayTests() {
    TestSurfaceCapacityPolicy();
    TestSurfaceOffsetMapping();
    TestIslandSurfaceEnvelope();
    TestSurfaceCapacityAcrossDpiAndMorph();
    TestPainterCachePolicy();
    return DisplayTestSummary{g_checks, g_failures};
}

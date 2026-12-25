// 播放态频谱动效测试：条数边界、有效区间、帧间连续性、中轴包络与动态范围。
// 全部断言针对纯动效模型，不创建窗口、不依赖绘制后端。
#include "ui/core/motion/spectrum_motion.h"

#include <algorithm>
#include <cmath>
#include <iostream>

struct SpectrumTestSummary {
    int checks{0};
    int failures{0};
};

namespace {

using namespace gw::motion;

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cout << "FAIL: " << message << "\n";
    }
}

// 合成器节拍上限按 90fps 采样：模型必须在该步长下依然连续
constexpr double kFrameStep = 1.0 / 90.0;

void TestBarCountBoundaries() {
    float bars[kSpectrumBars + 3]{};
    Check(SampleSpectrumBars(0.0, 0, bars) == 0, "零条数不写入采样");
    Check(SampleSpectrumBars(0.0, -4, bars) == 0, "负条数不写入采样");
    Check(SampleSpectrumBars(0.0, kSpectrumBars + 3, bars) == kSpectrumBars,
          "条数按模型上限截断");
    Check(SampleSpectrumBars(0.0, 1, bars) == 1, "单条可采样");
    Check(bars[0] >= kSpectrumTrough && bars[0] <= kSpectrumCrest,
          "单条采样落在有效区间");
    Check(SampleSpectrumBars(0.0, 2, nullptr) == 0, "空输出缓冲不写入");
}

void TestRangeAndNoSaturation() {
    float bars[kSpectrumBars]{};
    bool in_range = true;
    bool saturated = false;
    for (double time = 0.0; time < 40.0; time += kFrameStep) {
        const int sampled = SampleSpectrumBars(time, kSpectrumBars, bars);
        for (int index = 0; index < sampled; ++index) {
            if (bars[index] < kSpectrumTrough || bars[index] > kSpectrumCrest) {
                in_range = false;
            }
            if (bars[index] <= kSpectrumTrough + 0.001f ||
                bars[index] >= kSpectrumCrest - 0.001f) {
                saturated = true;
            }
        }
    }
    Check(in_range, "全部采样落在有效区间");
    Check(!saturated, "采样不触及区间边界，长时间运行不出现平顶");
}

void TestFrameContinuity() {
    float previous[kSpectrumBars]{};
    float current[kSpectrumBars]{};
    SampleSpectrumBars(0.0, kSpectrumBars, previous);
    float largest = 0.0f;
    for (double time = kFrameStep; time < 20.0; time += kFrameStep) {
        SampleSpectrumBars(time, kSpectrumBars, current);
        for (int index = 0; index < kSpectrumBars; ++index) {
            largest = std::max(largest, std::fabs(current[index] - previous[index]));
        }
        std::copy(current, current + kSpectrumBars, previous);
    }
    Check(largest < 0.06f, "相邻 90fps 帧的条高变化足够小，画面不抽动");
}

void TestAxisEnvelope() {
    float bars[kSpectrumBars]{};
    double center = 0.0;
    double edges = 0.0;
    int samples = 0;
    for (double time = 0.0; time < 30.0; time += kFrameStep) {
        SampleSpectrumBars(time, kSpectrumBars, bars);
        center += bars[kSpectrumBars / 2];
        edges += (bars[0] + bars[kSpectrumBars - 1]) * 0.5;
        ++samples;
    }
    Check(samples > 0 && center / samples > edges / samples * 1.15,
          "中轴条能量高于两侧条，视觉重心稳定在图标中心");
}

void TestDynamicRange() {
    float low[kSpectrumBars];
    float high[kSpectrumBars];
    float bars[kSpectrumBars]{};
    for (int index = 0; index < kSpectrumBars; ++index) {
        low[index] = 1.0f;
        high[index] = 0.0f;
    }
    for (double time = 0.0; time < 90.0; time += kFrameStep) {
        SampleSpectrumBars(time, kSpectrumBars, bars);
        for (int index = 0; index < kSpectrumBars; ++index) {
            low[index] = std::min(low[index], bars[index]);
            high[index] = std::max(high[index], bars[index]);
        }
    }
    for (int index = 0; index < kSpectrumBars; ++index) {
        Check(high[index] - low[index] > 0.40f, "每根条都有明显起伏，不出现静止条");
    }
}

}  // namespace

SpectrumTestSummary RunSpectrumTests() {
    TestBarCountBoundaries();
    TestRangeAndNoSaturation();
    TestFrameContinuity();
    TestAxisEnvelope();
    TestDynamicRange();
    SpectrumTestSummary summary;
    summary.checks = g_checks;
    summary.failures = g_failures;
    return summary;
}

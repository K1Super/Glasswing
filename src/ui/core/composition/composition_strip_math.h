#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gw {

// 条带表面容纳三份同相内容：任意起播相位都能覆盖视口，循环回绕前后画面一致；
// 周期 = 实测文字宽 + 间隔，时长由速度推导，体系内不出现帧率常量。
inline constexpr int kMarqueeStripCopies = 3;

// 条带层失败后的重建退避：首次 2s，逐次翻倍，封顶 60s。
// 瞬时故障不会把整个会话永久降级为静态标题，也不会形成高频重建风暴。
inline constexpr std::uint64_t kStripRetryInitialDelayMs = 2000;
inline constexpr std::uint64_t kStripRetryMaxDelayMs = 60000;

inline std::uint64_t StripRetryDelayMs(int attempt) {
    if (attempt <= 1) {
        return kStripRetryInitialDelayMs;
    }
    std::uint64_t delay = kStripRetryInitialDelayMs;
    for (int i = 1; i < attempt && delay < kStripRetryMaxDelayMs; ++i) {
        delay *= 2;
    }
    return std::min(delay, kStripRetryMaxDelayMs);
}

// 条带退避状态：只保存尝试序号与下次可重建时刻，推进逻辑全部为纯函数，
// 时序可以脱离合成器直接断言。
struct StripRetryState {
    int attempt{0};
    std::uint64_t due_ms{0};
};

struct StripRetryDecision {
    // 到点且允许重建：调用方应立即销毁并重建条带层
    bool rebuild{false};
    // 距离下次重建的等待时长；0 表示无需等待（已就绪或不再重试）
    std::uint64_t wait_ms{0};
};

// 推进退避判定：就绪即清零；首次观察到失败时登记最短等待；
// 到点返回可重建，但不在查询侧消耗尝试次数。
inline StripRetryDecision StripRetryStep(StripRetryState& state,
                                         bool strip_ready,
                                         bool strip_failed,
                                         std::uint64_t now_ms) {
    if (strip_ready) {
        state = {};
        return {};
    }
    if (!strip_failed) {
        return {};
    }
    if (state.due_ms == 0) {
        state.attempt = state.attempt > 0 ? state.attempt : 1;
        state.due_ms = now_ms + StripRetryDelayMs(state.attempt);
        return {false, state.due_ms - now_ms};
    }
    if (now_ms < state.due_ms) {
        return {false, state.due_ms - now_ms};
    }
    return {true, 0};
}

// 重建完成后登记下一次等待：只在真正执行重建时调用，避免空转消耗退避档位。
inline std::uint64_t StripRetryConsume(StripRetryState& state, std::uint64_t now_ms) {
    state.attempt = state.attempt > 0 ? state.attempt + 1 : 1;
    state.due_ms = now_ms + StripRetryDelayMs(state.attempt);
    return state.due_ms - now_ms;
}

struct MarqueeStripGeometry {
    float cycle_dip{0.0f};
    float strip_width_dip{0.0f};
    float duration_seconds{0.0f};
};

inline MarqueeStripGeometry ComputeMarqueeStripGeometry(float text_width_dip,
                                                       float speed_dip_per_second,
                                                       float gap_dip) {
    MarqueeStripGeometry geometry;
    const float width = std::max(0.0f, text_width_dip);
    const float gap = std::max(0.0f, gap_dip);
    geometry.cycle_dip = width + gap;
    geometry.strip_width_dip = geometry.cycle_dip * static_cast<float>(kMarqueeStripCopies);
    geometry.duration_seconds =
        speed_dip_per_second > 0.0f ? geometry.cycle_dip / speed_dip_per_second : 0.0f;
    return geometry;
}

// 视口两端固定淡出的渐变停靠点：alpha 0 → 1 → 1 → 0；
// 淡出宽度按视口宽的一半封顶，窄视口仍保留实心可读区。
struct MarqueeFadeStops {
    float offset[4]{0.0f, 0.0f, 1.0f, 1.0f};
    float alpha[4]{1.0f, 1.0f, 1.0f, 1.0f};
};

// 羽化必须构成非退化边界：两端各留实心可读区，中线仍为完全不透明。
// 条带只在羽化有效时允许上屏，退化几何一律回落静态标题，
// 不允许以二值几何裁剪替代淡出。
inline bool MarqueeFadeValid(float viewport_width_dip, float fade_dip) {
    return viewport_width_dip > 0.0f && fade_dip > 0.0f &&
           fade_dip * 2.0f < viewport_width_dip;
}

inline MarqueeFadeStops ComputeMarqueeFadeStops(float viewport_width_dip, float fade_dip) {
    MarqueeFadeStops stops;
    if (!(viewport_width_dip > 0.0f)) {
        return stops;
    }
    const float clamped = std::clamp(fade_dip, 0.0f, viewport_width_dip * 0.5f);
    if (!(clamped > 0.0f)) {
        return stops;
    }
    const float edge = clamped / viewport_width_dip;
    stops.offset[0] = 0.0f;
    stops.offset[1] = edge;
    stops.offset[2] = 1.0f - edge;
    stops.offset[3] = 1.0f;
    stops.alpha[0] = 0.0f;
    stops.alpha[1] = 1.0f;
    stops.alpha[2] = 1.0f;
    stops.alpha[3] = 0.0f;
    return stops;
}

// 轮播相位按周期取模推进：条带与静态回落共用同一相位，
// 冻结后从冻结值接续，不因呈现方式切换跳字。
inline float MarqueePhaseAt(float anchor_phase_dip,
                            double anchor_seconds,
                            double now_seconds,
                            float speed_dip_per_second,
                            float cycle_dip) {
    if (!(cycle_dip > 0.0f)) {
        return 0.0f;
    }
    const double elapsed = std::max(0.0, now_seconds - anchor_seconds);
    double phase = static_cast<double>(anchor_phase_dip) +
                   elapsed * static_cast<double>(speed_dip_per_second);
    phase = std::fmod(phase, static_cast<double>(cycle_dip));
    if (phase < 0.0) {
        phase += static_cast<double>(cycle_dip);
    }
    return std::clamp(static_cast<float>(phase), 0.0f, cycle_dip);
}

// 轮播相位时钟：条带与静态回落共用的唯一事实源。
// 运行态按速度连续推进；冻结态保持可见值不动，恢复时从冻结值接续；
// 周期变化（DPI/显示器档位切换）只按整周期折算，不做归零重置。
struct MarqueePhaseClock {
    float phase_dip{0.0f};
    double started_seconds{0.0};
    float cycle_dip{0.0f};
    bool running{false};
};

inline float MarqueeClockPhaseAt(const MarqueePhaseClock& clock,
                                 double now_seconds,
                                 float speed_dip_per_second) {
    if (!(clock.cycle_dip > 0.0f)) {
        return 0.0f;
    }
    if (!clock.running) {
        // 冻结时返回冻结值：冻结区间不计入位移，恢复后不产生倒退
        return std::clamp(clock.phase_dip, 0.0f, clock.cycle_dip);
    }
    return MarqueePhaseAt(clock.phase_dip, clock.started_seconds, now_seconds,
                          speed_dip_per_second, clock.cycle_dip);
}

inline void MarqueeClockFreeze(MarqueePhaseClock& clock,
                               double now_seconds,
                               float speed_dip_per_second) {
    if (!clock.running) {
        return;
    }
    clock.phase_dip = MarqueeClockPhaseAt(clock, now_seconds, speed_dip_per_second);
    clock.started_seconds = now_seconds;
    clock.running = false;
}

inline void MarqueeClockResume(MarqueePhaseClock& clock, double now_seconds) {
    if (clock.running) {
        return;
    }
    clock.started_seconds = now_seconds;
    clock.running = true;
}

inline void MarqueeClockReset(MarqueePhaseClock& clock, double now_seconds) {
    clock.phase_dip = 0.0f;
    clock.started_seconds = now_seconds;
    clock.cycle_dip = 0.0f;
    clock.running = false;
}

// 周期重定基：DPI/显示器变化导致量化周期切换时，把当前可见相位按新周期折算。
// 只允许整周期回绕（内容按周期重复，回绕前后画面一致），绝不把相位归零；
// 重定基后锚点移到当前时刻，此后按新周期连续推进，不产生跳字。
inline void MarqueeClockRebaseCycle(MarqueePhaseClock& clock,
                                    float new_cycle_dip,
                                    double now_seconds,
                                    float speed_dip_per_second) {
    if (!(new_cycle_dip > 0.0f)) {
        clock.cycle_dip = 0.0f;
        return;
    }
    if (!(clock.cycle_dip > 0.0f) || clock.cycle_dip == new_cycle_dip) {
        clock.cycle_dip = new_cycle_dip;
        return;
    }
    const float visible = MarqueeClockPhaseAt(clock, now_seconds, speed_dip_per_second);
    double rebased =
        std::fmod(static_cast<double>(visible), static_cast<double>(new_cycle_dip));
    if (rebased < 0.0) {
        rebased += static_cast<double>(new_cycle_dip);
    }
    clock.phase_dip = std::clamp(static_cast<float>(rebased), 0.0f, new_cycle_dip);
    clock.started_seconds = now_seconds;
    clock.cycle_dip = new_cycle_dip;
}

// 条带周期按物理像素取整：条带表面、合成器动画与相位时钟共用同一周期，
// 长时间运行后静态回落与条带不会产生亚像素漂移。
inline float QuantizeMarqueeCycleDip(float cycle_dip, unsigned dpi) {
    if (!(cycle_dip > 0.0f)) {
        return 0.0f;
    }
    const unsigned resolved_dpi = dpi > 0 ? dpi : 96;
    const double scale = static_cast<double>(resolved_dpi) / 96.0;
    const int pixels = std::max(1, static_cast<int>(std::llround(cycle_dip * scale)));
    return static_cast<float>(static_cast<double>(pixels) * 96.0 /
                              static_cast<double>(resolved_dpi));
}

}  // namespace gw

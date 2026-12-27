#pragma once

// 媒体进度投影：把一次性快照按播放速率外推到“现在”。
// 纯函数，不依赖窗口与系统时钟来源，供界面与单测共用。
#include "platform/media/media_session.h"

#include <algorithm>
#include <cstdint>

namespace gw {

// 进度语义：时长未知（直播或元数据缺失）时不画轨道、不显示剩余时间与时间标签；
// seek 仅在已知时长且系统声明可跳转时开放。
struct MediaProgressSemantics {
    bool track_visible{false};
    bool remaining_visible{false};
    bool seekable{false};
    bool live{false};

    bool operator==(const MediaProgressSemantics& other) const = default;
};

inline MediaProgressSemantics ResolveMediaProgress(bool has_duration, bool can_seek) {
    const bool known = has_duration;
    return MediaProgressSemantics{known, known, known && can_seek, !known};
}

// playing 为 false 时位置冻结在快照值；
// 时钟回跳（now 早于捕获时刻）不外推，避免进度倒退。
inline double ProjectMediaPosition(const MediaSnapshot& snapshot, bool playing,
                                   std::uint64_t now_ms) {
    double position = snapshot.position_seconds;
    if (playing) {
        const double elapsed =
            now_ms > snapshot.captured_ms
                ? static_cast<double>(now_ms - snapshot.captured_ms) / 1000.0
                : 0.0;
        position += elapsed * snapshot.playback_rate;
    }
    return std::clamp(position, 0.0, std::max(0.0, snapshot.duration_seconds));
}

}  // namespace gw

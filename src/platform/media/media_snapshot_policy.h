#pragma once

// 媒体快照治理：内容去重与封面迁移判定的纯函数，不依赖 WinRT 与会话状态。
// 采集线程按判定结果决定是否发布、是否清空缓存与是否重载封面，界面与单测消费同一套语义。
#include "platform/media/media_session.h"

#include <cmath>
#include <cstdint>

namespace gw {

// 快照内容是否等价：位置不参与比较（进度由本地外推），
// 变速播放必须视为变化，否则界面会按旧速率持续偏离。
inline bool MediaSnapshotSameContent(const MediaSnapshot& left, const MediaSnapshot& right) {
    if (left.available != right.available || left.playing != right.playing ||
        left.can_previous != right.can_previous || left.can_toggle != right.can_toggle ||
        left.can_next != right.can_next || left.can_seek != right.can_seek ||
        left.title != right.title || left.artist != right.artist ||
        left.source_app != right.source_app) {
        return false;
    }
    const std::uint64_t left_art = left.artwork ? left.artwork->id : 0;
    const std::uint64_t right_art = right.artwork ? right.artwork->id : 0;
    if (left_art != right_art) {
        return false;
    }
    if (std::abs(left.playback_rate - right.playback_rate) > 0.001) {
        return false;
    }
    return std::abs(left.duration_seconds - right.duration_seconds) < 0.5;
}

// 曲目身份是否变化：只有标题、歌手或来源应用变化才启动内容交叉淡化。
// 封面指针变化由身份槽封面接管相位负责，不能重复触发内容交接。
inline bool MediaContentIdentityChanged(const MediaSnapshot& left,
                                        const MediaSnapshot& right) {
    return left.title != right.title || left.artist != right.artist ||
           left.source_app != right.source_app;
}

// 元数据读取失败时是否沿用上一份展示：会话一致、上一份在场且确有标题才继承，
// 否则退回占位文案。一次读取超时不应把已经正确的曲目降级成占位内容。
inline bool CanCarryPreviousMedia(bool previous_available,
                                  bool same_source,
                                  bool previous_has_title) {
    return previous_available && same_source && previous_has_title;
}

// 封面缓存迁移决策：身份变化时必须清空缓存并重新加载，首帧不能出现新标题配旧封面；
// 无封面且冷却到期只重试加载，不清空已缓存的封面。
struct MediaArtworkDecision {
    bool clear_cached{false};
    bool reload{false};
};

inline MediaArtworkDecision PlanArtworkRefresh(bool signature_changed,
                                               bool session_changed,
                                               bool has_artwork,
                                               bool retry_due) {
    MediaArtworkDecision decision;
    if (signature_changed || session_changed) {
        decision.clear_cached = true;
        decision.reload = true;
        return decision;
    }
    decision.reload = !has_artwork && retry_due;
    return decision;
}

}  // namespace gw

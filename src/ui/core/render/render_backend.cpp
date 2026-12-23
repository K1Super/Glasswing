#include "ui/core/render/render_backend.h"

#include <algorithm>

namespace gw {

DrawAction DrawFailurePolicy(DrawFailureDomain domain, int consecutive, bool generation_match) {
    // 旧设备代际的失败只忽略本次：重建当前代际资源不会修复旧代际的失败
    if (!generation_match || consecutive <= 0) {
        return DrawAction::Ignore;
    }
    switch (domain) {
        case DrawFailureDomain::Surface:
            // 连续 3 次表面失败才整体回退一次，其余只重建表面
            return consecutive >= 3 ? DrawAction::FallbackBackend
                                    : DrawAction::RebuildSurface;
        case DrawFailureDomain::Target:
            return consecutive >= 3 ? DrawAction::RebuildDevice
                                    : DrawAction::RebuildTarget;
        case DrawFailureDomain::Device:
            return consecutive >= 3 ? DrawAction::FallbackBackend
                                    : DrawAction::RebuildDevice;
        case DrawFailureDomain::Content:
            // 内容失败不涉及资源：重绘无法修复时也不得升级为设备重建
            return DrawAction::Ignore;
    }
    return DrawAction::Ignore;
}

StripFailureAction StripFailurePolicy(HRESULT hr, int consecutive) {
    if (IsDeviceLostResult(hr)) {
        return StripFailureAction::FallbackWholeWindow;
    }
    return consecutive <= 0 ? StripFailureAction::RetryOnce
                            : StripFailureAction::FallbackWholeWindow;
}

DrawAction DrawFailureTracker::Report(DrawFailureDomain domain, bool generation_match) {
    if (!generation_match) {
        return DrawAction::Ignore;
    }
    const int index = static_cast<int>(domain);
    if (index < 0 || index >= kDomainCount) {
        return DrawAction::Ignore;
    }
    ++consecutive_[index];
    return DrawFailurePolicy(domain, consecutive_[index], true);
}

int DrawFailureTracker::consecutive(DrawFailureDomain domain) const {
    const int index = static_cast<int>(domain);
    if (index < 0 || index >= kDomainCount) {
        return 0;
    }
    return consecutive_[index];
}

void DrawFailureTracker::Succeeded() {
    Reset();
}

void DrawFailureTracker::Reset() {
    for (int& count : consecutive_) {
        count = 0;
    }
}

DrawAction ApplyDrawFailure(DrawFailureTracker& tracker,
                            RenderBackend& backend,
                            DrawFailureDomain domain,
                            bool generation_match) {
    const DrawAction action = tracker.Report(domain, generation_match);
    switch (action) {
        case DrawAction::Ignore:
            break;
        case DrawAction::RebuildSurface:
            backend.ReleaseSurface();
            break;
        case DrawAction::RebuildTarget:
            backend.ReleaseTarget();
            break;
        case DrawAction::RebuildDevice:
            backend.ReleaseDeviceResources();
            break;
        case DrawAction::FallbackBackend:
            backend.FallbackBackend();
            break;
    }
    return action;
}

SurfaceBroker::Decision SurfaceBroker::Resolve(int required_width,
                                               int required_height,
                                               int budget_width,
                                               int budget_height,
                                               int current_width,
                                               int current_height,
                                               std::uint64_t surface_generation,
                                               std::uint64_t device_generation) const {
    Decision decision;
    if (required_width <= 0 || required_height <= 0) {
        decision.kind = Kind::Reject;
        return decision;
    }
    decision.width = std::max(required_width, budget_width);
    decision.height = std::max(required_height, budget_height);
    decision.width = std::max(decision.width, 1);
    decision.height = std::max(decision.height, 1);
    const bool same_generation = surface_generation != 0 &&
                                 surface_generation == device_generation;
    const bool covers = current_width >= decision.width && current_height >= decision.height;
    decision.kind = same_generation && covers ? Kind::Reuse : Kind::Rebuild;
    return decision;
}

}  // namespace gw

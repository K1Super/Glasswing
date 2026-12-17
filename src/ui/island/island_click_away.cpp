#include "ui/island/island_click_away.h"

namespace gw {

bool IsDismissSurface(IslandHit::Kind kind) {
    return kind == IslandHit::Kind::Blank || kind == IslandHit::Kind::ListSurface;
}

bool IsOutsidePressEligible(bool expanded, bool gesture_busy, bool inside_window) {
    return expanded && !gesture_busy && !inside_window;
}

bool ShouldDismissOnOutsideRelease(bool expanded, bool gesture_busy, bool drag_entered,
                                   bool pointer_dragged) {
    return expanded && !gesture_busy && !drag_entered && !pointer_dragged;
}

}  // namespace gw

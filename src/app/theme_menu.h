#pragma once

// 主题菜单唯一映射表：托盘菜单项、命令分发与单选范围都由本表生成，
// 新增主题只需增加一行，禁止在两处维护 if/else 链。
#include "app/app_constants.h"
#include "base/i18n/strings.h"
#include "ui/core/theme/theme.h"

#include <iterator>

namespace gw {

struct ThemeMenuEntry {
    ThemeKind kind;
    int command;
    i18n::StringId label;
};

inline constexpr ThemeMenuEntry kThemeMenuEntries[] = {
    {ThemeKind::Glass, kTrayCommandThemeGlass, i18n::StringId::ThemeGlass},
    {ThemeKind::Frost, kTrayCommandThemeFrost, i18n::StringId::ThemeFrost},
    {ThemeKind::Prism, kTrayCommandThemePrism, i18n::StringId::ThemePrism},
    {ThemeKind::Reflection, kTrayCommandThemeReflection, i18n::StringId::ThemeReflection},
};

inline constexpr int kThemeMenuCommandFirst = kTrayCommandThemeGlass;
inline constexpr int kThemeMenuCommandLast = kTrayCommandThemeReflection;

// 单选范围要求命令连续且覆盖全部主题项，否则托盘单选状态会错位。
static_assert(kThemeMenuCommandLast - kThemeMenuCommandFirst + 1 ==
                  static_cast<int>(std::size(kThemeMenuEntries)),
              "主题命令 ID 必须连续并与映射表一一对应");

inline ThemeKind ThemeKindForCommand(int command) {
    for (const ThemeMenuEntry& entry : kThemeMenuEntries) {
        if (entry.command == command) {
            return entry.kind;
        }
    }
    return ThemeKind::Glass;
}

inline int ThemeCommandForKind(ThemeKind kind) {
    for (const ThemeMenuEntry& entry : kThemeMenuEntries) {
        if (entry.kind == kind) {
            return entry.command;
        }
    }
    return kTrayCommandThemeGlass;
}

}  // namespace gw

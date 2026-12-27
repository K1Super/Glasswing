#pragma once

// 语言菜单唯一映射表：托盘菜单项、命令分发与单选范围都由本表生成，
// 新增语言源只需增加一行，禁止在两处维护 if/else 链。
#include "app/app_constants.h"
#include "base/i18n/language.h"
#include "base/i18n/strings.h"

#include <iterator>

namespace gw {

struct LanguageMenuEntry {
    i18n::LanguagePreference preference;
    int command;
    i18n::StringId label;
};

inline constexpr LanguageMenuEntry kLanguageMenuEntries[] = {
    {i18n::LanguagePreference::System, kTrayCommandLanguageSystem,
     i18n::StringId::TrayLanguageSystem},
    {i18n::LanguagePreference::Chinese, kTrayCommandLanguageChinese,
     i18n::StringId::TrayLanguageChinese},
    {i18n::LanguagePreference::English, kTrayCommandLanguageEnglish,
     i18n::StringId::TrayLanguageEnglish},
};

inline constexpr int kLanguageMenuCommandFirst = kTrayCommandLanguageSystem;
inline constexpr int kLanguageMenuCommandLast = kTrayCommandLanguageEnglish;

// 单选范围要求命令连续且覆盖全部语言项，否则托盘单选状态会错位。
static_assert(kLanguageMenuCommandLast - kLanguageMenuCommandFirst + 1 ==
                  static_cast<int>(std::size(kLanguageMenuEntries)),
              "语言命令 ID 必须连续并与映射表一一对应");

inline i18n::LanguagePreference LanguagePreferenceForCommand(int command) {
    for (const LanguageMenuEntry& entry : kLanguageMenuEntries) {
        if (entry.command == command) {
            return entry.preference;
        }
    }
    return i18n::LanguagePreference::System;
}

inline int LanguageCommandForPreference(i18n::LanguagePreference preference) {
    for (const LanguageMenuEntry& entry : kLanguageMenuEntries) {
        if (entry.preference == preference) {
            return entry.command;
        }
    }
    return kTrayCommandLanguageSystem;
}

}  // namespace gw

#include "base/i18n/language.h"

#include <windows.h>

#include <atomic>

namespace gw::i18n {
namespace {

// 当前语言：界面线程独占写入，任意线程读取；用原子量避免读到撕裂值
std::atomic<Language> g_language{Language::Chinese};

}  // namespace

LanguagePreference ParseLanguagePreference(const std::wstring& value) {
    if (value == kPreferenceChinese) {
        return LanguagePreference::Chinese;
    }
    if (value == kPreferenceEnglish) {
        return LanguagePreference::English;
    }
    // 缺失、空串与未知键统一回退跟随系统
    return LanguagePreference::System;
}

const wchar_t* LanguagePreferenceValue(LanguagePreference preference) {
    switch (preference) {
        case LanguagePreference::Chinese:
            return kPreferenceChinese;
        case LanguagePreference::English:
            return kPreferenceEnglish;
        case LanguagePreference::System:
            break;
    }
    return kPreferenceSystem;
}

Language ResolveLanguage(LanguagePreference preference, std::uint32_t system_ui_language_id) {
    if (preference == LanguagePreference::Chinese) {
        return Language::Chinese;
    }
    if (preference == LanguagePreference::English) {
        return Language::English;
    }
    // 简繁同属中文族，共用中文词条；其余系统语言一律英文
    return PRIMARYLANGID(system_ui_language_id) == LANG_CHINESE ? Language::Chinese
                                                               : Language::English;
}

Language SystemLanguage() {
    return ResolveLanguage(LanguagePreference::System,
                           static_cast<std::uint32_t>(GetUserDefaultUILanguage()));
}

Language EffectiveLanguage(LanguagePreference preference) {
    return ResolveLanguage(preference, static_cast<std::uint32_t>(GetUserDefaultUILanguage()));
}

Language CurrentLanguage() { return g_language.load(std::memory_order_relaxed); }

void SetCurrentLanguage(Language language) {
    g_language.store(language, std::memory_order_relaxed);
}

}  // namespace gw::i18n

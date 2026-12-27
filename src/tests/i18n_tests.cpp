// 国际化词条回归：哨兵完整性、ID 顺序、伪本地化扩展、语言源解析与偏好往返。
// 全部为纯函数或临时目录夹具，不启动界面、不触碰真实用户目录。
#include "base/i18n/language.h"
#include "base/i18n/strings.h"
#include "platform/storage/preferences.h"
#include "platform/storage/store_format.h"

#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <string_view>

namespace {

void Check(bool condition, const char* message, int* checks, int* failures) {
    ++*checks;
    if (!condition) {
        ++*failures;
        std::cout << "FAIL: " << message << "\n";
    }
}

// 哨兵标签格式：GW-I18N/<表版本>/<词条总数>
bool ParseSentinelTag(const wchar_t* tag, std::size_t* version, std::size_t* count) {
    if (tag == nullptr) {
        return false;
    }
    const std::wstring_view text(tag);
    const std::wstring_view prefix = L"GW-I18N/";
    if (text.substr(0, prefix.size()) != prefix) {
        return false;
    }
    const std::wstring_view rest = text.substr(prefix.size());
    const std::size_t slash = rest.find(L'/');
    if (slash == std::wstring_view::npos || slash == 0 || slash + 1 >= rest.size()) {
        return false;
    }
    const auto parse_number = [](std::wstring_view piece, std::size_t* value) {
        std::size_t result = 0;
        for (const wchar_t ch : piece) {
            if (ch < L'0' || ch > L'9') {
                return false;
            }
            result = result * 10 + static_cast<std::size_t>(ch - L'0');
        }
        *value = result;
        return true;
    };
    return parse_number(rest.substr(0, slash), version) &&
           parse_number(rest.substr(slash + 1), count);
}

bool ContainsCjk(const wchar_t* text) {
    for (const wchar_t* cursor = text; cursor != nullptr && *cursor != L'\0'; ++cursor) {
        if (*cursor >= 0x4E00 && *cursor <= 0x9FFF) {
            return true;
        }
    }
    return false;
}

void TestSentinelAndEntries(int* checks, int* failures) {
    using gw::i18n::kTableVersion;
    using gw::i18n::kTextEntryCount;
    using gw::i18n::StringId;

    const std::span<const gw::i18n::TextEntry> entries = gw::i18n::TextEntries();
    Check(!entries.empty(), "词条表必须可遍历", checks, failures);
    Check(entries.size() == kTextEntryCount, "词条表长度必须与词条计数一致", checks, failures);

    // 哨兵固定在首位：表版本与词条总数可被机器解析
    Check(kTextEntryCount >= 2, "词条表至少包含哨兵与一条有效词条", checks, failures);
    Check(entries[0].id == StringId::Sentinel, "词条表首条必须是哨兵记录", checks, failures);
    std::size_t version = 0;
    std::size_t count = 0;
    Check(ParseSentinelTag(entries[0].zh, &version, &count),
          "哨兵中文标签格式可解析", checks, failures);
    Check(ParseSentinelTag(entries[0].en, &version, &count),
          "哨兵英文标签格式可解析", checks, failures);
    Check(version == kTableVersion, "哨兵表版本必须与常量一致", checks, failures);
    Check(count == kTextEntryCount, "哨兵词条总数必须与表长度一致", checks, failures);
    Check(kTextEntryCount == static_cast<std::size_t>(StringId::Count),
          "词条表长度必须与 StringId 计数一致", checks, failures);

    // ID 必须稠密且按声明顺序排列：TextFor 依赖 ID 即下标
    bool dense = true;
    bool non_empty = true;
    bool notes_present = true;
    for (std::size_t index = 0; index < kTextEntryCount; ++index) {
        const gw::i18n::TextEntry& entry = entries[index];
        if (entry.id != static_cast<StringId>(index)) {
            dense = false;
        }
        if (index == 0) {
            continue;
        }
        if (entry.zh == nullptr || entry.en == nullptr || entry.zh[0] == L'\0' ||
            entry.en[0] == L'\0') {
            non_empty = false;
        }
        if (entry.note == nullptr || entry.note[0] == '\0') {
            notes_present = false;
        }
    }
    Check(dense, "词条 ID 必须与下标一一对应且无重复", checks, failures);
    Check(non_empty, "每条词条的中英文都必须非空", checks, failures);
    Check(notes_present, "每条词条都必须登记维护备注", checks, failures);

    // 中英组合不得重复登记：重复意味着同一文案出现两个 ID
    bool unique_pairs = true;
    for (std::size_t left = 1; left < kTextEntryCount; ++left) {
        for (std::size_t right = left + 1; right < kTextEntryCount; ++right) {
            if (std::wstring_view(entries[left].zh) == entries[right].zh &&
                std::wstring_view(entries[left].en) == entries[right].en) {
                unique_pairs = false;
            }
        }
    }
    Check(unique_pairs, "中英词条组合不得重复", checks, failures);

    // 两种语言都必须可寻址，越界返回空串而非空指针
    bool lookup_ok = true;
    for (std::size_t index = 0; index < kTextEntryCount; ++index) {
        const auto id = static_cast<StringId>(index);
        if (gw::i18n::TextFor(id, gw::i18n::Language::Chinese) != entries[index].zh ||
            gw::i18n::TextFor(id, gw::i18n::Language::English) != entries[index].en) {
            lookup_ok = false;
        }
    }
    Check(lookup_ok, "指定语言寻址必须返回对应词条", checks, failures);
    Check(gw::i18n::TextFor(StringId::Count, gw::i18n::Language::Chinese)[0] == L'\0',
          "越界词条必须返回空串", checks, failures);
}

void TestCurrentLanguageLookup(int* checks, int* failures) {
    using namespace gw::i18n;
    const Language previous = CurrentLanguage();
    SetCurrentLanguage(Language::English);
    bool english_ok = true;
    for (std::size_t index = 0; index < kTextEntryCount; ++index) {
        const auto id = static_cast<StringId>(index);
        if (Text(id) != TextFor(id, Language::English)) {
            english_ok = false;
        }
    }
    Check(english_ok, "当前语言为英文时全部词条取英文表", checks, failures);
    SetCurrentLanguage(Language::Chinese);
    bool chinese_ok = true;
    for (std::size_t index = 0; index < kTextEntryCount; ++index) {
        const auto id = static_cast<StringId>(index);
        if (Text(id) != TextFor(id, Language::Chinese)) {
            chinese_ok = false;
        }
    }
    Check(chinese_ok, "当前语言为中文时全部词条取中文表", checks, failures);
    Check(ContainsCjk(Text(StringId::TrayLanguage)), "中文词条必须包含中文文案", checks, failures);
    SetCurrentLanguage(previous);
}

void TestPseudoLocalization(int* checks, int* failures) {
    using namespace gw::i18n;
    bool expanded = true;
    bool bracketed = true;
    bool keeps_source = true;
    for (std::size_t index = 1; index < kTextEntryCount; ++index) {
        const auto id = static_cast<StringId>(index);
        for (const Language language : {Language::Chinese, Language::English}) {
            const std::wstring source = TextFor(id, language);
            const std::wstring pseudo = PseudoLocalize(source);
            const std::size_t target = (source.size() * 14 + 9) / 10;
            if (pseudo.size() < target || pseudo.size() < source.size() + 2) {
                expanded = false;
            }
            if (pseudo.front() != L'〔' || pseudo.back() != L'〕') {
                bracketed = false;
            }
            if (pseudo.find(source) != 1) {
                keeps_source = false;
            }
        }
    }
    Check(expanded, "伪本地化必须把每条词条扩展到至少 140% 长度", checks, failures);
    Check(bracketed, "伪本地化必须以界标包裹，便于目视核对", checks, failures);
    Check(keeps_source, "伪本地化必须完整保留原文", checks, failures);
    Check(PseudoLocalize(L"").size() == 2, "空文案伪本地化退化为纯界标", checks, failures);

    SetCurrentLanguage(Language::Chinese);
    Check(!PseudoLocalizedText(StringId::TrayLanguage).empty(),
          "按当前语言取词条伪本地化必须非空", checks, failures);
}

void TestCountFormatting(int* checks, int* failures) {
    using namespace gw::i18n;
    const Language previous = CurrentLanguage();
    SetCurrentLanguage(Language::Chinese);
    const std::wstring formatted = FormatCount(StringId::ClipMetaFileCount, 7);
    Check(formatted.find(L"%d") == std::wstring::npos,
          "计数格式化必须替换全部占位符", checks, failures);
    Check(formatted.find(L"7") != std::wstring::npos, "计数格式化必须写入数量", checks,
          failures);
    Check(FormatCount(StringId::ClipKindText, 3) == Text(StringId::ClipKindText),
          "无占位符词条必须原样返回", checks, failures);
    const std::wstring combined =
        FormatTextCount(StringId::ClipPreviewFilesFormat, L"report.pdf", 3);
    Check(combined.find(L"report.pdf") != std::wstring::npos &&
              combined.find(L"3") != std::wstring::npos &&
              combined.find(L"%s") == std::wstring::npos &&
              combined.find(L"%d") == std::wstring::npos,
          "双占位格式化必须同时替换文本与数量", checks, failures);
    SetCurrentLanguage(Language::English);
    const std::wstring english = FormatCount(StringId::ClipMetaFileCount, 2);
    Check(english.find(L"2") != std::wstring::npos && english.find(L"%d") == std::wstring::npos,
          "英文词条同样替换计数占位符", checks, failures);
    SetCurrentLanguage(previous);
}

void TestLanguagePreference(int* checks, int* failures) {
    using namespace gw::i18n;

    // 偏好键解析与序列化互为逆运算；未知键回退跟随系统
    Check(ParseLanguagePreference(L"system") == LanguagePreference::System,
          "system 解析为跟随系统", checks, failures);
    Check(ParseLanguagePreference(L"zh") == LanguagePreference::Chinese,
          "zh 解析为中文", checks, failures);
    Check(ParseLanguagePreference(L"en") == LanguagePreference::English,
          "en 解析为英文", checks, failures);
    Check(ParseLanguagePreference(L"") == LanguagePreference::System,
          "空值回退跟随系统", checks, failures);
    Check(ParseLanguagePreference(L"zh-CN") == LanguagePreference::System,
          "未知值回退跟随系统", checks, failures);
    Check(std::wstring(LanguagePreferenceValue(LanguagePreference::System)) == L"system" &&
              std::wstring(LanguagePreferenceValue(LanguagePreference::Chinese)) == L"zh" &&
              std::wstring(LanguagePreferenceValue(LanguagePreference::English)) == L"en",
          "偏好序列化必须与解析键一致", checks, failures);

    // 生效语言：偏好优先；跟随系统时仅中文族用中文
    Check(ResolveLanguage(LanguagePreference::Chinese, 0x0409) == Language::Chinese,
          "显式中文不受系统语言影响", checks, failures);
    Check(ResolveLanguage(LanguagePreference::English, 0x0804) == Language::English,
          "显式英文不受系统语言影响", checks, failures);
    Check(ResolveLanguage(LanguagePreference::System, 0x0804) == Language::Chinese,
          "简体中文系统使用中文", checks, failures);
    Check(ResolveLanguage(LanguagePreference::System, 0x0404) == Language::Chinese,
          "繁体中文系统同样使用中文", checks, failures);
    Check(ResolveLanguage(LanguagePreference::System, 0x0409) == Language::English,
          "非中文系统使用英文", checks, failures);
    Check(ResolveLanguage(LanguagePreference::System, 0x0411) == Language::English,
          "其它语言系统统一使用英文", checks, failures);
    Check(SystemLanguage() == EffectiveLanguage(LanguagePreference::System),
          "跟随系统必须与系统语言折算一致", checks, failures);
}

void TestLanguagePersistence(const std::filesystem::path& root, int* checks, int* failures) {
    const std::filesystem::path dir = root / "i18n";
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    const std::filesystem::path path = dir / L"preferences.txt";

    {
        gw::Preferences preferences;
        Check(preferences.language == L"system", "语言偏好默认跟随系统", checks, failures);
        preferences.dock_visible = false;
        preferences.language = L"zh";
        Check(preferences.Save(path), "语言偏好写入成功", checks, failures);
    }
    {
        gw::Preferences preferences;
        Check(preferences.Load(path) == gw::store::ReadStatus::Ok, "语言偏好读取成功", checks,
              failures);
        Check(preferences.language == L"zh", "语言偏好往返一致", checks, failures);
        Check(!preferences.dock_visible, "语言保存不得破坏同一文件的其它配置", checks, failures);
    }

    // 未知语言键保持默认，且不影响同一文件中的其它配置
    const std::filesystem::path invalid = dir / L"preferences-invalid.txt";
    Check(gw::store::WriteLines(invalid, {L"glasswing.preferences/1", L"language=xx",
                                          L"appearance=frost"}),
          "非法语言值夹具写入成功", checks, failures);
    gw::Preferences preferences;
    Check(preferences.Load(invalid) == gw::store::ReadStatus::Ok, "非法语言值仍可读取", checks,
          failures);
    Check(preferences.language == L"system", "非法语言值必须回退跟随系统", checks, failures);
    Check(preferences.appearance == L"frost", "非法语言值不得影响其它配置", checks, failures);
}

}  // namespace

void RunI18nTests(const std::filesystem::path& root, int* checks, int* failures) {
    TestSentinelAndEntries(checks, failures);
    TestCurrentLanguageLookup(checks, failures);
    TestPseudoLocalization(checks, failures);
    TestCountFormatting(checks, failures);
    TestLanguagePreference(checks, failures);
    TestLanguagePersistence(root, checks, failures);
}

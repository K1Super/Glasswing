#pragma once

// 语言源：全局单一事实源。界面线程写入，任意线程只读；
// 切换只改当前语言并广播，词条由各窗口按当前语言在绘制时解析。
#include <cstdint>
#include <string>

namespace gw::i18n {

// 用户偏好：跟随系统 / 中文 / English
enum class LanguagePreference { System, Chinese, English };

// 生效语言：词条表只维护中文与英文两种
enum class Language { Chinese, English };

// 偏好键：持久化到 preferences 的稳定字符串；缺失或未知值一律按跟随系统处理
inline constexpr wchar_t kPreferenceSystem[] = L"system";
inline constexpr wchar_t kPreferenceChinese[] = L"zh";
inline constexpr wchar_t kPreferenceEnglish[] = L"en";

// 偏好键解析与序列化互为逆运算；未知键回退跟随系统
LanguagePreference ParseLanguagePreference(const std::wstring& value);
const wchar_t* LanguagePreferenceValue(LanguagePreference preference);

// 纯函数：偏好 × 系统 UI 语言 ID 折算生效语言。
// 系统语言仅区分中文族与非中文族，非中文一律英文，不引入第三种词条表。
Language ResolveLanguage(LanguagePreference preference, std::uint32_t system_ui_language_id);

// 读取系统 UI 语言并折算；只在初始化与「跟随系统」切换时调用
Language SystemLanguage();

// 偏好折算为生效语言
Language EffectiveLanguage(LanguagePreference preference);

// 当前语言：初始化前默认中文；由界面线程在广播前写入
Language CurrentLanguage();
void SetCurrentLanguage(Language language);

}  // namespace gw::i18n

#include "platform/media/media_source.h"

#include "base/i18n/strings.h"

#include <algorithm>
#include <cwctype>

namespace gw {
namespace {

struct SourceMapping {
    const wchar_t* token;
    i18n::StringId name;
};

// 命中顺序即优先级：先匹配更具辨识度的来源标识，再回退到通用清理。
// token 为小写子串，覆盖浏览器、系统播放器与常见音乐客户端。
constexpr SourceMapping kSources[] = {
    {L"microsoftedge", i18n::StringId::MediaAppEdge},
    {L"msedge", i18n::StringId::MediaAppEdge},
    {L"zunemusic", i18n::StringId::MediaAppMediaPlayer},
    {L"windowsmediaplayer", i18n::StringId::MediaAppWindowsMediaPlayer},
    {L"chrome", i18n::StringId::MediaAppChrome},
    {L"firefox", i18n::StringId::MediaAppFirefox},
    {L"spotify", i18n::StringId::MediaAppSpotify},
    {L"cloudmusic", i18n::StringId::MediaAppNetEase},
    {L"netease", i18n::StringId::MediaAppNetEase},
    {L"qqmusic", i18n::StringId::MediaAppQQMusic},
    {L"kugou", i18n::StringId::MediaAppKugou},
    {L"kuwo", i18n::StringId::MediaAppKuwo},
    {L"bilibili", i18n::StringId::MediaAppBilibili},
    {L"potplayer", i18n::StringId::MediaAppPotPlayer},
    {L"foobar", i18n::StringId::MediaAppFoobar},
    {L"aimp", i18n::StringId::MediaAppAimp},
    {L"vlc", i18n::StringId::MediaAppVlc},
};

std::wstring LowerCase(const std::wstring& value) {
    std::wstring out = value;
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch)));
    });
    return out;
}

// 包族名的发布者哈希固定为 13 位小写字母或数字（例如 8wekyb3d8bbwe）。
// 只有该形态才允许按下划线截断名称，避免误伤自带下划线的可执行名与路径。
bool IsPublisherHash(const std::wstring& value) {
    constexpr size_t kPublisherHashLength = 13;
    if (value.size() != kPublisherHashLength) {
        return false;
    }
    return std::all_of(value.begin(), value.end(), [](wchar_t ch) {
        return (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9');
    });
}

// 未知来源的清理规则：AUMID 形如
//   <Publisher>.<Package>_<PublisherHash>!<ApplicationId>、<ExeName> 或完整路径。
// 先按路径取文件名，再去可执行后缀；仅当尾部是发布者哈希时按 '_' 截断，
// 最后取命名空间末段。清理后仍残留路径分量的输入一律返回空串，
// 宁可回退到「系统媒体」也不把路径片段当应用名显示。
std::wstring GenericSourceName(const std::wstring& app_user_model_id) {
    std::wstring token = app_user_model_id;
    if (const size_t bang = token.find(L'!'); bang != std::wstring::npos) {
        token.erase(bang);
    }
    // 未打包应用的 AUMID 可能是完整路径：先收敛到文件名
    if (const size_t separator = token.find_last_of(L"\\/");
        separator != std::wstring::npos) {
        token.erase(0, separator + 1);
    }
    constexpr size_t kExeLength = 4;
    if (token.size() > kExeLength &&
        LowerCase(token.substr(token.size() - kExeLength)) == L".exe") {
        token.erase(token.size() - kExeLength);
    }
    if (const size_t underscore = token.find_last_of(L'_');
        underscore != std::wstring::npos && underscore + 1 < token.size() &&
        IsPublisherHash(token.substr(underscore + 1))) {
        token.erase(underscore);
    }
    if (const size_t dot = token.find_last_of(L'.');
        dot != std::wstring::npos && dot + 1 < token.size()) {
        token.erase(0, dot + 1);
    }
    if (token.find_first_of(L"\\/:") != std::wstring::npos) {
        return {};
    }
    return token;
}

}  // namespace

std::wstring MediaSourceDisplayName(const std::wstring& app_user_model_id) {
    if (app_user_model_id.empty()) {
        return {};
    }
    const std::wstring lowered = LowerCase(app_user_model_id);
    for (const SourceMapping& mapping : kSources) {
        if (lowered.find(mapping.token) != std::wstring::npos) {
            return i18n::Text(mapping.name);
        }
    }
    return GenericSourceName(app_user_model_id);
}

std::wstring MediaSecondaryLabel(const std::wstring& artist,
                                 const std::wstring& app_user_model_id) {
    if (!artist.empty()) {
        return artist;
    }
    const std::wstring source = MediaSourceDisplayName(app_user_model_id);
    return source.empty() ? std::wstring(i18n::Text(i18n::StringId::MediaAppSystem)) : source;
}

}  // namespace gw

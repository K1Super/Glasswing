#include "base/i18n/strings.h"

#include <iterator>

namespace gw::i18n {
namespace {

// 词条表：首条固定为哨兵，标签格式 GW-I18N/<表版本>/<词条总数>
constexpr TextEntry kEntries[] = {
    {StringId::Sentinel, L"GW-I18N/1/100", L"GW-I18N/1/100", "哨兵：表版本与词条总数"},
    {StringId::TrayLanguage, L"语言", L"Language", "托盘语言菜单入口"},
    {StringId::TrayLanguageSystem, L"跟随系统", L"Follow system", "语言源：跟随系统"},
    {StringId::TrayLanguageChinese, L"中文", L"中文", "语言源：中文"},
    {StringId::TrayLanguageEnglish, L"English", L"English", "语言源：English"},
    {StringId::ClipboardRecentHeader, L"最近复制", L"Recent copies", "剪贴板页标题"},
    {StringId::ClipboardEmptyTitle, L"复制的内容会出现在这里", L"Copied content appears here",
     "剪贴板空态主文"},
    {StringId::ClipboardEmptyHint, L"支持文本、图片与文件", L"Text, images and files",
     "剪贴板空态提示"},
    {StringId::ClipKindText, L"文本", L"Text", "剪贴板条目类型"},
    {StringId::ClipKindImage, L"图片", L"Image", "剪贴板条目类型"},
    {StringId::ClipKindFiles, L"文件", L"Files", "剪贴板条目类型"},
    {StringId::ClipMetaFileCount, L"文件 · %d 项", L"Files · %d items", "多文件条目类型与数量"},
    {StringId::Copied, L"已复制", L"Copied", "复制成功反馈"},
    {StringId::StagingHeader, L"暂存文件", L"Staged files", "暂存页标题"},
    {StringId::StagingDropHint, L"松开以暂存 %d 个项目", L"Release to stage %d items",
     "外部拖入暂存提示"},
    {StringId::StagingEmptyTitle, L"拖入文件暂存", L"Drop files to stage", "暂存空态主文"},
    {StringId::StagingEmptyHint, L"仅记录路径，不复制文件", L"Paths only, no file copies",
     "暂存空态提示"},
    {StringId::ScreenshotRecentHeader, L"最近截图", L"Recent captures", "截图页标题"},
    {StringId::ScreenshotEmptyTitle, L"截图会出现在这里", L"Captures appear here",
     "截图空态主文"},
    {StringId::ScreenshotEmptyHint, L"Win + Shift + S 或 PrtScn 自动保存",
     L"Auto-saved from Win + Shift + S or PrtScn", "截图空态提示"},
    {StringId::ScreenshotSourceFolder, L"截图文件夹", L"Screenshot folder", "截图来源"},
    {StringId::ScreenshotSourceSystem, L"系统截图", L"System capture", "截图来源"},
    {StringId::ScreenshotHeadlinePrefix, L"截图", L"Screenshot", "速览截图标题前缀"},
    {StringId::MediaUnknownTrack, L"未知曲目", L"Unknown track", "媒体标题回退"},
    {StringId::MediaPlaying, L"正在播放", L"Now playing", "播放态"},
    {StringId::MediaPaused, L"已暂停", L"Paused", "暂停态"},
    {StringId::MediaIdleTitle, L"未在播放", L"Not playing", "媒体空态主文"},
    {StringId::MediaIdleHint, L"播放媒体后，这里会显示曲目与进度",
     L"Play media to see the track and progress", "媒体空态提示"},
    {StringId::IslandNothingRecent, L"暂无最近内容", L"Nothing recent", "速览空态"},
    {StringId::DockEmptyTitle, L"将应用拖到这里固定", L"Drag apps here to pin",
     "任务栏空态主文"},
    {StringId::DockEmptyHint, L"拖动图标或快捷方式即可添加", L"Drop icons or shortcuts to add",
     "任务栏空态提示"},
    {StringId::AppFallbackName, L"应用", L"App", "应用名回退"},
    {StringId::MenuCopy, L"复制", L"Copy", "菜单：复制"},
    {StringId::MenuRemove, L"移除", L"Remove", "菜单：移除条目"},
    {StringId::MenuClearClipboard, L"清理全部剪贴板", L"Clear all clipboard",
     "菜单：清空剪贴板"},
    {StringId::MenuClearScreenshots, L"清理全部截图", L"Clear all captures",
     "菜单：清空截图"},
    {StringId::MenuClearStaging, L"清理全部暂存", L"Clear all staged", "菜单：清空暂存"},
    {StringId::MenuView, L"查看", L"View", "菜单：用默认查看器打开"},
    {StringId::MenuRevealInFolder, L"在文件夹中显示", L"Show in folder", "菜单：定位文件"},
    {StringId::MenuDeleteScreenshot, L"删除截图", L"Delete capture", "菜单：删除单张截图"},
    {StringId::MenuCopyFile, L"复制文件", L"Copy file", "菜单：键盘复制文件"},
    {StringId::MenuCutFile, L"剪切文件", L"Cut file", "菜单：键盘剪切文件"},
    {StringId::MenuClearConfirm, L"再次点击确认清理", L"Click again to clear",
     "菜单：清空二次确认"},
    {StringId::ToastCopyFailed, L"复制失败", L"Copy failed", "复制失败提示"},
    {StringId::ToastRemoved, L"已移除", L"Removed", "移除成功提示"},
    {StringId::ToastRemoveFailed, L"移除失败", L"Remove failed", "移除失败提示"},
    {StringId::ToastScreenshotDeleted, L"已删除截图", L"Capture deleted", "删除截图成功提示"},
    {StringId::ToastDeleteFailed, L"删除失败", L"Delete failed", "删除失败提示"},
    {StringId::ToastActionFailed, L"操作失败", L"Action failed", "操作失败提示"},
    {StringId::ToastTrackSwitchFailed, L"切换失败", L"Couldn't switch track",
     "媒体切歌失败提示"},
    {StringId::ToastScreenshotsCleared, L"已清空截图", L"Captures cleared",
     "清空截图提示"},
    {StringId::ToastStagingCleared, L"已清空暂存", L"Staged items cleared", "清空暂存提示"},
    {StringId::ToastClipboardCleared, L"已清空剪贴板", L"Clipboard cleared",
     "清空剪贴板提示"},
    {StringId::ToastSourceMissing, L"源文件已失效", L"Source file is gone",
     "拖出源文件失效提示"},
    {StringId::ToastDragResultUnknown, L"未能确认拖出结果", L"Couldn't confirm the drag result",
     "拖出结果未确认提示"},
    {StringId::ToastMovedOut, L"已移出", L"Moved out", "移出成功提示"},
    {StringId::ToastStagedFormat, L"已暂存 %d 个项目", L"Staged %d items", "暂存成功提示"},
    {StringId::ToastStagingFull, L"暂存已满，最多 %d 项", L"Staging is full (limit %d items)",
     "暂存数量超限提示"},
    {StringId::ToastStagingDuplicate, L"已在暂存中", L"Already staged", "重复暂存提示"},
    {StringId::ToastSeekFailed, L"跳转失败", L"Couldn't seek", "媒体跳转失败提示"},
    {StringId::ScreenshotTaken, L"已截图", L"Screenshot taken", "截图提示"},
    {StringId::DockMenuSwitchToWindow, L"切换到「%s」", L"Switch to \"%s\"",
     "任务栏菜单：切换窗口"},
    {StringId::DockMenuMoreWindows, L"还有 %d 个窗口", L"%d more windows",
     "任务栏菜单：省略窗口数"},
    {StringId::DockMenuUnpin, L"从任务栏移除", L"Unpin from taskbar", "任务栏菜单：取消固定"},
    {StringId::DockMenuPin, L"固定到任务栏", L"Pin to taskbar", "任务栏菜单：固定"},
    {StringId::DockMenuNewWindow, L"新建窗口", L"New window", "任务栏菜单：新建窗口"},
    {StringId::DockMenuReveal, L"在资源管理器中显示", L"Show in File Explorer",
     "任务栏菜单：定位程序"},
    {StringId::DockMenuCloseWindow, L"关闭窗口", L"Close window", "任务栏菜单：关闭窗口"},
    {StringId::ThemeGlass, L"光感", L"Luminous", "主题显示名"},
    {StringId::ThemeFrost, L"磨砂", L"Frosted", "主题显示名"},
    {StringId::ThemePrism, L"棱镜", L"Prism", "主题显示名"},
    {StringId::ThemeReflection, L"浮影", L"Reflection", "主题显示名"},
    {StringId::TrayShowIsland, L"显示灵动岛", L"Show island", "托盘菜单：灵动岛开关"},
    {StringId::TrayShowDock, L"显示任务栏", L"Show taskbar", "托盘菜单：任务栏开关"},
    {StringId::TraySwitchTheme, L"切换主题", L"Switch theme", "托盘菜单：主题入口"},
    {StringId::TrayAutostart, L"开机自启", L"Launch at sign-in", "托盘菜单：开机自启"},
    {StringId::TrayExit, L"退出 Glasswing", L"Exit Glasswing", "托盘菜单：退出"},
    {StringId::HotkeyUnavailable,
     L"全局热键 Ctrl+Alt+Space 注册失败，请从托盘菜单打开面板。",
     L"Couldn't register Ctrl+Alt+Space. Open the panel from the tray menu.",
     "全局热键注册失败"},
    {StringId::MediaAppMediaPlayer, L"媒体播放器", L"Media Player", "媒体来源显示名"},
    {StringId::MediaAppNetEase, L"网易云音乐", L"NetEase Cloud Music", "媒体来源显示名"},
    {StringId::MediaAppQQMusic, L"QQ 音乐", L"QQ Music", "媒体来源显示名"},
    {StringId::MediaAppKugou, L"酷狗音乐", L"Kugou Music", "媒体来源显示名"},
    {StringId::MediaAppKuwo, L"酷我音乐", L"Kuwo Music", "媒体来源显示名"},
    {StringId::MediaAppBilibili, L"哔哩哔哩", L"Bilibili", "媒体来源显示名"},
    {StringId::MediaAppSystem, L"系统媒体", L"System media", "媒体来源回退"},
    {StringId::MediaAppEdge, L"Microsoft Edge", L"Microsoft Edge", "媒体来源显示名"},
    {StringId::MediaAppWindowsMediaPlayer, L"Windows Media Player", L"Windows Media Player",
     "媒体来源显示名"},
    {StringId::MediaAppChrome, L"Google Chrome", L"Google Chrome", "媒体来源显示名"},
    {StringId::MediaAppFirefox, L"Mozilla Firefox", L"Mozilla Firefox", "媒体来源显示名"},
    {StringId::MediaAppSpotify, L"Spotify", L"Spotify", "媒体来源显示名"},
    {StringId::MediaAppPotPlayer, L"PotPlayer", L"PotPlayer", "媒体来源显示名"},
    {StringId::MediaAppFoobar, L"foobar2000", L"foobar2000", "媒体来源显示名"},
    {StringId::MediaAppAimp, L"AIMP", L"AIMP", "媒体来源显示名"},
    {StringId::MediaAppVlc, L"VLC", L"VLC", "媒体来源显示名"},
    {StringId::FolderFallback, L"文件夹", L"Folder", "目录入口回退名"},
    {StringId::ClipPreviewFilesFormat, L"%s 等 %d 个文件", L"%s · %d files",
     "多文件剪贴板预览"},
    {StringId::AutostartWriteFailed,
     L"开机自启设置未能写入，请检查当前用户权限后重试。",
     L"Couldn't write the launch-at-sign-in setting. Check permissions and try again.",
     "开机自启写入失败"},
    {StringId::TabMedia, L"媒体", L"Media", "面板页签：媒体"},
    {StringId::TabStaged, L"暂存", L"Staged", "面板页签：暂存"},
    {StringId::A11yClose, L"关闭", L"Close", "无障碍：关闭按钮"},
};

// 词条数量必须与 ID 一一对应：新增 ID 忘记补词条会在此处编译失败
static_assert(std::size(kEntries) == kTextEntryCount,
              "词条表数量必须与 StringId 一一对应");

}  // namespace

std::span<const TextEntry> TextEntries() { return kEntries; }

const wchar_t* TextFor(StringId id, Language language) {
    const std::size_t index = static_cast<std::size_t>(id);
    if (index >= kTextEntryCount) {
        return L"";
    }
    const TextEntry& entry = kEntries[index];
    return language == Language::English ? entry.en : entry.zh;
}

const wchar_t* Text(StringId id) { return TextFor(id, CurrentLanguage()); }

std::wstring FormatCount(StringId id, std::size_t count) {
    std::wstring text = Text(id);
    const std::wstring_view placeholder = L"%d";
    const std::wstring number = std::to_wstring(count);
    std::size_t position = 0;
    while ((position = text.find(placeholder, position)) != std::wstring::npos) {
        text.replace(position, placeholder.size(), number);
        position += number.size();
    }
    return text;
}

std::wstring FormatText(StringId id, const std::wstring& value) {
    std::wstring text = Text(id);
    const std::wstring_view placeholder = L"%s";
    std::size_t position = 0;
    while ((position = text.find(placeholder, position)) != std::wstring::npos) {
        text.replace(position, placeholder.size(), value);
        position += value.size();
    }
    return text;
}

std::wstring FormatTextCount(StringId id, const std::wstring& value, std::size_t count) {
    // 单次扫描替换：插入内容不参与后续占位符匹配
    const std::wstring text = Text(id);
    const std::wstring number = std::to_wstring(count);
    std::wstring result;
    result.reserve(text.size() + value.size() + number.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == L'%' && index + 1 < text.size()) {
            if (text[index + 1] == L's') {
                result.append(value);
                ++index;
                continue;
            }
            if (text[index + 1] == L'd') {
                result.append(number);
                ++index;
                continue;
            }
        }
        result.push_back(text[index]);
    }
    return result;
}

std::wstring PseudoLocalize(std::wstring_view text) {
    // 伪本地化：保留原文并补足到 140% 长度，两端加界标便于目视核对；
    // 填充使用全宽字符，对英文词条同样保证视觉宽度不低于 +40%
    const std::size_t target = (text.size() * 14 + 9) / 10;
    std::wstring result;
    result.reserve(target + 2);
    result.push_back(L'〔');
    result.append(text);
    if (result.size() + 1 < target) {
        result.append(target - result.size() - 1, L'汉');
    }
    result.push_back(L'〕');
    return result;
}

std::wstring PseudoLocalizedText(StringId id) { return PseudoLocalize(Text(id)); }

}  // namespace gw::i18n

#pragma once

// 词条表：用户可见文案的唯一来源。首条为哨兵记录（表版本 + 词条总数），
// 完整性由单元测试遍历校验；渲染器与控制流禁止直接写字面量文案。
#include "base/i18n/language.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace gw::i18n {

enum class StringId : std::uint16_t {
    // 哨兵必须固定在首位：TextFor 按 ID 直接寻址，条目顺序即 ID 顺序
    Sentinel = 0,
    TrayLanguage,
    TrayLanguageSystem,
    TrayLanguageChinese,
    TrayLanguageEnglish,
    // 面板：剪贴板
    ClipboardRecentHeader,
    ClipboardEmptyTitle,
    ClipboardEmptyHint,
    ClipKindText,
    ClipKindImage,
    ClipKindFiles,
    ClipMetaFileCount,
    Copied,
    // 面板：暂存
    StagingHeader,
    StagingDropHint,
    StagingEmptyTitle,
    StagingEmptyHint,
    // 面板：截图
    ScreenshotRecentHeader,
    ScreenshotEmptyTitle,
    ScreenshotEmptyHint,
    ScreenshotSourceFolder,
    ScreenshotSourceSystem,
    ScreenshotHeadlinePrefix,
    // 面板：媒体
    MediaUnknownTrack,
    MediaPlaying,
    MediaPaused,
    MediaIdleTitle,
    MediaIdleHint,
    IslandNothingRecent,
    // 任务栏
    DockEmptyTitle,
    DockEmptyHint,
    AppFallbackName,
    // 灵动岛右键菜单
    MenuCopy,
    MenuRemove,
    MenuClearClipboard,
    MenuClearScreenshots,
    MenuClearStaging,
    MenuView,
    MenuRevealInFolder,
    MenuDeleteScreenshot,
    MenuCopyFile,
    MenuCutFile,
    MenuClearConfirm,
    // 提示与 Toast
    ToastCopyFailed,
    ToastRemoved,
    ToastRemoveFailed,
    ToastScreenshotDeleted,
    ToastDeleteFailed,
    ToastActionFailed,
    ToastTrackSwitchFailed,
    ToastScreenshotsCleared,
    ToastStagingCleared,
    ToastClipboardCleared,
    ToastSourceMissing,
    ToastDragResultUnknown,
    ToastMovedOut,
    ToastStagedFormat,
    ToastStagingFull,
    ToastStagingDuplicate,
    ToastSeekFailed,
    ScreenshotTaken,
    // 任务栏菜单
    DockMenuSwitchToWindow,
    DockMenuMoreWindows,
    DockMenuUnpin,
    DockMenuPin,
    DockMenuNewWindow,
    DockMenuReveal,
    DockMenuCloseWindow,
    // 主题显示名
    ThemeGlass,
    ThemeFrost,
    ThemePrism,
    ThemeReflection,
    // 托盘菜单
    TrayShowIsland,
    TrayShowDock,
    TraySwitchTheme,
    TrayAutostart,
    TrayExit,
    HotkeyUnavailable,
    // 媒体来源显示名
    MediaAppMediaPlayer,
    MediaAppNetEase,
    MediaAppQQMusic,
    MediaAppKugou,
    MediaAppKuwo,
    MediaAppBilibili,
    MediaAppSystem,
    MediaAppEdge,
    MediaAppWindowsMediaPlayer,
    MediaAppChrome,
    MediaAppFirefox,
    MediaAppSpotify,
    MediaAppPotPlayer,
    MediaAppFoobar,
    MediaAppAimp,
    MediaAppVlc,
    // 回退与错误
    FolderFallback,
    ClipPreviewFilesFormat,
    AutostartWriteFailed,
    // 无障碍描述
    TabMedia,
    TabStaged,
    A11yClose,
    // 末尾计数项不占词条：新增词条时无需改动任何现有 ID
    Count,
};

struct TextEntry {
    StringId id;
    const wchar_t* zh;
    const wchar_t* en;
    // 备注只面向维护者，不参与渲染
    const char* note;
};

inline constexpr std::uint32_t kTableVersion = 1;
inline constexpr std::size_t kTextEntryCount = static_cast<std::size_t>(StringId::Count);

// 全量遍历入口：哨兵、ID 顺序与中英非空由测试逐条校验
std::span<const TextEntry> TextEntries();

// 指定语言取词条；越界返回空串，绝不返回空指针
const wchar_t* TextFor(StringId id, Language language);
// 当前语言取词条
const wchar_t* Text(StringId id);
// 计数格式化：替换词条内全部 %d 占位符；无占位符时原样返回
std::wstring FormatCount(StringId id, std::size_t count);
// 文本占位：替换词条内全部 %s 占位符；无占位符时原样返回
std::wstring FormatText(StringId id, const std::wstring& value);
// 双占位格式化：同时替换 %s 与 %d，单次扫描，插入内容不会被再次替换
std::wstring FormatTextCount(StringId id, const std::wstring& value, std::size_t count);

// 伪本地化：保留原文并补齐到 140% 长度，两端加界标，用于长文案与裁剪验收
std::wstring PseudoLocalize(std::wstring_view text);
// 按当前语言取词条后伪本地化
std::wstring PseudoLocalizedText(StringId id);

}  // namespace gw::i18n

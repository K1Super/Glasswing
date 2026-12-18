#pragma once

// 截图索引职责：截图条目的纯数据契约、行式索引编解码与来源识别。
// 该层不持有窗口、线程或磁盘句柄，便于单元测试与跨版本演进。
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gw {

enum class ScreenshotSource { Clipboard, Folder };

struct ScreenshotMeta {
    std::uint64_t id{0};
    std::uint64_t captured_ms{0};
    // 解码后像素哈希：双通道来源合并与文件名都以此为准
    std::uint64_t pixel_hash{0};
    int width{0};
    int height{0};
    ScreenshotSource source{ScreenshotSource::Clipboard};
    // 截图库自持的 PNG 文件名，不含目录
    std::wstring file_name;
};

inline constexpr wchar_t kScreenshotIndexHeader[] = L"glasswing.screenshots/1";

std::wstring ScreenshotSourceToText(ScreenshotSource source);
ScreenshotSource ScreenshotTextToSource(const std::wstring& value);

std::vector<std::wstring> SerializeScreenshotIndex(const std::vector<ScreenshotMeta>& entries);
// 单行解析：字段数、数值范围与文件名合法性任一不满足即拒绝。
bool ParseScreenshotIndexLine(const std::wstring& line, ScreenshotMeta* out);
// 从库内文件名 shot_<16 位十六进制>.png 解析内容哈希：索引丢失时用于重建
bool ParseHashFromFileName(std::wstring_view file_name, std::uint64_t* hash);

// 截屏工具进程名识别：只有系统截屏链路产生的剪贴板图片才进入截图库。
bool IsScreenshotProducerName(std::wstring_view exe_name);
// 剪贴板图片是否属于系统截图：截图工具直接认定；
// Windows 11 系统截屏经剪贴板服务窗口（CLIPBRDWNDCLASS）写入，同样认定；
// explorer 仅在图片尺寸与显示器完全一致（整屏截取）时认定，避免误收普通图片复制。
bool IsScreenshotClipboardSource(std::wstring_view exe_name,
                                 std::wstring_view owner_class,
                                 bool monitor_size_match);
// 截图目录中的候选文件：只接受常见位图扩展名。
bool IsScreenshotImageFile(std::wstring_view file_name);

// 显示器尺寸快照：单屏与并集尺寸都参与 explorer 整屏截图判定。
struct MonitorSize {
    int width{0};
    int height{0};
};
// 仅由界面线程调用：避免在工作线程并发枚举显示器。
std::vector<MonitorSize> EnumerateMonitorSizes();
bool MonitorSizesMatch(const std::vector<MonitorSize>& sizes, int width, int height);

// 截图提示去重：同像素画面在时间窗内只提示一次，跨通道共用同一份历史。
inline constexpr std::uint64_t kScreenshotNoticeCoalesceMs = 8000;
inline constexpr std::uint64_t kScreenshotFileFreshMs = 15000;

struct ScreenshotSignalRecord {
    std::uint64_t hash{0};
    std::uint64_t event_ms{0};
};

class ScreenshotSignalHistory {
public:
    static constexpr std::size_t kCapacity = 16;

    // 未命中同哈希记录时接受并登记；超容量淘汰最旧记录
    bool Record(std::uint64_t hash, std::uint64_t event_ms, std::uint64_t window_ms);
    void Clear();
    const std::vector<ScreenshotSignalRecord>& records() const { return records_; }

private:
    std::vector<ScreenshotSignalRecord> records_;
};

bool ShouldAcceptScreenshotNotice(ScreenshotSignalHistory& history,
                                  std::uint64_t hash,
                                  std::uint64_t event_ms,
                                  std::uint64_t window_ms);

// 文件写入时间落在事件时间前 15s 至后 2s 之间视为本次截图的新鲜写入
bool IsFreshScreenshotWrite(std::uint64_t write_ms,
                            std::uint64_t event_ms,
                            std::uint64_t window_ms);
// 读取文件最后写入时间（Unix 毫秒）；失败返回 0
std::uint64_t FileLastWriteUnixMs(const std::wstring& path);

}  // namespace gw

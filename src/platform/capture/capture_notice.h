#pragma once

// 复制与截图通知的纯数据契约：平台层只产出结构化事实，界面层负责呈现。
#include <cstddef>
#include <cstdint>

namespace gw {

enum class CaptureKind {
    Text,        // 外部文本复制
    Image,       // 外部图片复制（非系统截图的剪贴板图片，或截图库接管失败的回退）
    Files,       // 外部文件复制（CF_HDROP）
    Screenshot,  // 系统截图（剪贴板通道或截图文件夹通道）
};

struct CaptureNotice {
    CaptureKind kind{CaptureKind::Text};
    // 动作发生时刻（Unix 毫秒，用于新鲜度与跨通道去重）
    std::uint64_t captured_ms{0};
    // Files：文件数量
    int count{0};
    // Screenshot：原始宽高（未知为 0）
    int width{0};
    int height{0};
    // Screenshot：像素哈希
    std::uint64_t dedupe_hash{0};
};

// 每次剪贴板更新只选定一个槽位：文件 > 文本 > 可读 DIB / 有效 PNG
enum class ClipboardSlot { None, Files, Text, Image };

struct ClipboardGateInput {
    bool excluded{false};           // !CanIncludeContent()
    bool own_copy{false};           // HasOwnCopyMarker()
    bool has_parsable_files{false}; // CF_HDROP 且实际解析出 >=1 路径
    bool has_text{false};           // 已读取并校验：非空且 HasVisibleText 为真
    bool has_readable_dib{false};
    bool has_valid_png{false};  // 签名与 IHDR 校验通过
};

inline ClipboardSlot SelectClipboardSlot(const ClipboardGateInput& input) {
    if (input.excluded || input.own_copy) {
        return ClipboardSlot::None;
    }
    if (input.has_parsable_files) {
        return ClipboardSlot::Files;
    }
    if (input.has_text) {
        return ClipboardSlot::Text;
    }
    if (input.has_readable_dib || input.has_valid_png) {
        return ClipboardSlot::Image;
    }
    return ClipboardSlot::None;
}

// 校验 PNG 签名与 IHDR，解析大端宽高；短数据、坏签名、非 IHDR、0 或超上限返回 false
inline bool PngSizeFromBytes(const std::uint8_t* data,
                             std::size_t size,
                             int* width,
                             int* height) {
    if (data == nullptr || width == nullptr || height == nullptr || size < 24) {
        return false;
    }
    constexpr std::uint8_t kSignature[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    for (int i = 0; i < 8; ++i) {
        if (data[i] != kSignature[i]) {
            return false;
        }
    }
    if (data[12] != 'I' || data[13] != 'H' || data[14] != 'D' || data[15] != 'R') {
        return false;
    }
    const std::uint32_t parsed_width =
        (static_cast<std::uint32_t>(data[16]) << 24) |
        (static_cast<std::uint32_t>(data[17]) << 16) |
        (static_cast<std::uint32_t>(data[18]) << 8) |
        static_cast<std::uint32_t>(data[19]);
    const std::uint32_t parsed_height =
        (static_cast<std::uint32_t>(data[20]) << 24) |
        (static_cast<std::uint32_t>(data[21]) << 16) |
        (static_cast<std::uint32_t>(data[22]) << 8) |
        static_cast<std::uint32_t>(data[23]);
    if (parsed_width == 0 || parsed_height == 0 || parsed_width > 32768 ||
        parsed_height > 32768) {
        return false;
    }
    *width = static_cast<int>(parsed_width);
    *height = static_cast<int>(parsed_height);
    return true;
}

}  // namespace gw

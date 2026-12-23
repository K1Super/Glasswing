#include "platform/storage/store_format.h"

#include "base/log.h"
#include "base/win_util.h"

#include <windows.h>

#include <atomic>
#include <cstdio>

namespace gw::store {
namespace {

// 每次写入使用独立序号：即使两个线程同时写同一路径也不会共用临时文件
std::atomic<unsigned long> g_write_serial{0};

bool IsHex(wchar_t value) {
    return (value >= L'0' && value <= L'9') || (value >= L'A' && value <= L'F') ||
           (value >= L'a' && value <= L'f');
}

int HexValue(wchar_t value) {
    if (value >= L'0' && value <= L'9') {
        return value - L'0';
    }
    if (value >= L'A' && value <= L'F') {
        return value - L'A' + 10;
    }
    return value - L'a' + 10;
}

}  // namespace

std::wstring EscapeField(const std::wstring& value) {
    std::wstring result;
    result.reserve(value.size() + 8);
    for (const wchar_t ch : value) {
        switch (ch) {
            case L'%':
                result += L"%25";
                break;
            case L'\t':
                result += L"%09";
                break;
            case L'\r':
                result += L"%0D";
                break;
            case L'\n':
                result += L"%0A";
                break;
            default:
                result.push_back(ch);
                break;
        }
    }
    return result;
}

std::wstring UnescapeField(const std::wstring& value) {
    std::wstring result;
    result.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == L'%' && i + 2 < value.size() && IsHex(value[i + 1]) &&
            IsHex(value[i + 2])) {
            const wchar_t decoded =
                static_cast<wchar_t>(HexValue(value[i + 1]) * 16 + HexValue(value[i + 2]));
            result.push_back(decoded);
            i += 2;
            continue;
        }
        result.push_back(value[i]);
    }
    return result;
}

bool WriteLines(const std::wstring& path, const std::vector<std::wstring>& lines) {
    std::wstring text;
    for (const auto& line : lines) {
        text += line;
        text += L"\r\n";
    }
    const std::string utf8 = WideToUtf8(text);
    // 临时文件按进程 + 写入序号唯一：不同线程或会话并发保存时不会争抢同一临时文件
    const std::wstring temp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                              std::to_wstring(g_write_serial.fetch_add(1)) + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(),
                              GENERIC_WRITE,
                              0,
                              nullptr,
                              CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        Log::Warn("存储写入失败: " + WideToUtf8(temp));
        return false;
    }
    DWORD written = 0;
    const bool ok = WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written,
                              nullptr) != FALSE &&
                    written == utf8.size() && FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(temp.c_str());
        Log::Warn("存储写入未完成: " + WideToUtf8(temp));
        return false;
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        Log::Warn("存储替换失败: " + WideToUtf8(path));
        return false;
    }
    return true;
}

bool IsSafeFileName(std::wstring_view name) {
    if (name.empty() || name == L"." || name == L"..") {
        return false;
    }
    if (name.find(L'\\') != std::wstring_view::npos ||
        name.find(L'/') != std::wstring_view::npos ||
        name.find(L':') != std::wstring_view::npos) {
        return false;
    }
    return true;
}

ReadResult ReadLines(const std::wstring& path) {
    ReadResult result;
    HANDLE file = CreateFileW(path.c_str(),
                              GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr,
                              OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        result.status = (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                            ? ReadStatus::Missing
                            : ReadStatus::Unreadable;
        return result;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 || size.QuadPart > 64 * 1024 * 1024) {
        CloseHandle(file);
        result.status = ReadStatus::Oversize;
        return result;
    }
    if (size.QuadPart == 0) {
        // 0 字节属于空索引：可写，但不能据此回收任何数据
        CloseHandle(file);
        result.status = ReadStatus::Empty;
        return result;
    }
    std::string buffer(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    const bool ok = ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read,
                             nullptr) != FALSE;
    CloseHandle(file);
    if (!ok) {
        // 读取中断属于 I/O 故障：内容可能完好，不得当作损坏备份
        result.status = ReadStatus::Unreadable;
        return result;
    }
    buffer.resize(read);
    if (buffer.size() >= 3 && static_cast<unsigned char>(buffer[0]) == 0xEF &&
        static_cast<unsigned char>(buffer[1]) == 0xBB &&
        static_cast<unsigned char>(buffer[2]) == 0xBF) {
        buffer.erase(0, 3);
    }
    const std::wstring text = Utf8ToWide(buffer);
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) {
            end = text.size();
        }
        std::wstring line = text.substr(start, end - start);
        if (!line.empty() && line.back() == L'\r') {
            line.pop_back();
        }
        if (!line.empty()) {
            result.lines.push_back(std::move(line));
        }
        if (end == text.size()) {
            break;
        }
        start = end + 1;
    }
    if (result.lines.empty()) {
        // 只有空白字符同样视为内容损坏
        result.status = ReadStatus::Corrupt;
        return result;
    }
    result.status = ReadStatus::Ok;
    return result;
}

}  // namespace gw::store

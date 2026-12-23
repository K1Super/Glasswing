#pragma once

#include <string>

namespace gw {

class Log {
public:
    static bool Initialize(const std::wstring& path);
    static void Shutdown();

    static void Info(const std::string& message);
    static void Warn(const std::string& message);
    static void Error(const std::string& message);

    static std::wstring DefaultPath();

private:
    static void Write(const char* level, const std::string& message);
};

}  // namespace gw

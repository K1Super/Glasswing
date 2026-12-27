#include "platform/desktop/window_catalog.h"

#include "base/messages.h"
#include "platform/shell/app_identity.h"
#include "platform/runtime/async_job.h"
#include "platform/runtime/notify_target.h"
#include "platform/shell/icon_cache.h"
#include "base/i18n/strings.h"
#include "base/log.h"
#include "platform/shell/shell_icon.h"
#include "base/win_util.h"
#include "base/window_classes.h"
#include "platform/desktop/window_state.h"

#include <propsys.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace gw {
namespace {

using Microsoft::WRL::ComPtr;

constexpr uint64_t kPollIntervalMs = 1500;
// 窗口 AppUserModelID 为空时的重试周期：覆盖窗口创建后才写入 AUMID 的场景
constexpr uint64_t kAumidRetryMs = 10000;

struct EnumContext {
    std::vector<HWND> windows;
};

struct RawWindow {
    HWND hwnd{nullptr};
    std::wstring title;
    std::wstring exe_path;
    std::wstring aumid;
    std::wstring key;
};

BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lparam) {
    auto* context = reinterpret_cast<EnumContext*>(lparam);
    if (context == nullptr || hwnd == nullptr) {
        return TRUE;
    }
    if (!IsWindowVisible(hwnd)) {
        return TRUE;
    }
    if (hwnd == GetShellWindow()) {
        return TRUE;
    }
    const std::wstring class_name = GetWindowClassName(hwnd);
    if (class_name == kDockClass || class_name == kIslandClass || class_name == kTooltipClass ||
        class_name == kMenuClass || class_name == kPreviewClass ||
        class_name == kPreviewThumbClass || class_name == kHostClass) {
        return TRUE;
    }
    if (IsShellUiWindowClass(class_name)) {
        return TRUE;
    }
    const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex_style & WS_EX_TOOLWINDOW) != 0 && (ex_style & WS_EX_APPWINDOW) == 0) {
        return TRUE;
    }
    if ((ex_style & WS_EX_NOACTIVATE) != 0 && (ex_style & WS_EX_APPWINDOW) == 0) {
        return TRUE;
    }
    if (GetWindow(hwnd, GW_OWNER) != nullptr && (ex_style & WS_EX_APPWINDOW) == 0) {
        return TRUE;
    }
    if (IsWindowCloaked(hwnd)) {
        // 最小化的 UWP/WinUI 窗口会被 DWM 整体 cloak，但仍属于任务栏语义中的运行窗口：
        // 按 cloak 一律排除会让这些应用最小化后丢失运行条目与运行指示
        if (!IsIconic(hwnd)) {
            return TRUE;
        }
    }
    RECT rect{};
    if (!GetWindowRect(hwnd, &rect) || rect.right <= rect.left || rect.bottom <= rect.top) {
        // 最小化窗口的位置与尺寸可能被系统归零，但它仍在任务栏语义中运行
        if (!IsIconic(hwnd)) {
            return TRUE;
        }
    }
    context->windows.push_back(hwnd);
    return TRUE;
}

std::wstring ReadAumid(HWND hwnd) {
    ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store))) || !store) {
        return {};
    }
    PROPVARIANT value{};
    PropVariantInit(&value);
    std::wstring aumid;
    if (SUCCEEDED(store->GetValue(AppUserModelIdPropertyKey(), &value)) &&
        value.vt == VT_LPWSTR && value.pwszVal != nullptr) {
        aumid = value.pwszVal;
    }
    PropVariantClear(&value);
    return aumid;
}

std::wstring ProcessPath(DWORD pid) {
    if (pid == 0) {
        return {};
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return {};
    }
    wchar_t buffer[MAX_PATH * 4]{};
    DWORD size = static_cast<DWORD>(std::size(buffer));
    std::wstring result;
    if (QueryFullProcessImageNameW(process, 0, buffer, &size) && size > 0) {
        result.assign(buffer, size);
    }
    CloseHandle(process);
    return result;
}

std::wstring WindowTitle(HWND hwnd) {
    const int length = GetWindowTextLengthW(hwnd);
    if (length <= 0) {
        return {};
    }
    std::wstring title(static_cast<size_t>(length) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, title.data(), length + 1);
    title.resize(copied > 0 ? static_cast<size_t>(copied) : 0);
    return title;
}

std::wstring AumidDisplayName(const std::wstring& aumid) {
    if (aumid.empty()) {
        return {};
    }
    ComPtr<IShellItem> item;
    const std::wstring moniker = L"shell:AppsFolder\\" + aumid;
    if (FAILED(SHCreateItemFromParsingName(moniker.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
        !item) {
        return {};
    }
    PWSTR name = nullptr;
    std::wstring result;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name != nullptr) {
        result = name;
        CoTaskMemFree(name);
    }
    return result;
}

ImageRef WindowIcon(HWND hwnd) {
    const WPARAM candidates[] = {ICON_BIG, ICON_SMALL2, ICON_SMALL};
    for (const WPARAM candidate : candidates) {
        DWORD_PTR result = 0;
        if (SendMessageTimeoutW(hwnd, WM_GETICON, candidate, 0, SMTO_ABORTIFHUNG, 120,
                                &result) != 0 &&
            result != 0) {
            HICON copy = CopyIcon(reinterpret_cast<HICON>(result));
            if (copy != nullptr) {
                ImageRef image = ExtractHIconImage(copy, kShellIconBitmapSize);
                DestroyIcon(copy);
                if (image) {
                    return image;
                }
            }
        }
    }
    HICON class_icon = reinterpret_cast<HICON>(
        GetClassLongPtrW(hwnd, GCLP_HICON));
    if (class_icon == nullptr) {
        class_icon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    }
    if (class_icon != nullptr) {
        HICON copy = CopyIcon(class_icon);
        if (copy != nullptr) {
            ImageRef image = ExtractHIconImage(copy, kShellIconBitmapSize);
            DestroyIcon(copy);
            if (image) {
                return image;
            }
        }
    }
    return nullptr;
}

}  // namespace

struct WindowCatalog::Impl {
    struct GroupBuild {
        RunningApp app;
        std::vector<RunningWindow> windows;
    };

    // 窗口身份在窗口存活期内不变：跨进程查询只做一次，
    // 后续快照重建直接复用，事件驱动的高频刷新不再重复付出查询开销
    struct WindowIdentity {
        DWORD pid{0};
        std::wstring aumid;
        std::wstring exe_path;
        // 承载进程已归并到应用本体：身份固定为客户端可执行文件，
        // 辅助进程窗口自带的 AUMID 不再参与升级与重试
        bool companion{false};
        uint64_t aumid_checked_ms{0};
    };

    std::mutex mutex;
    std::shared_ptr<const CatalogSnapshot> current;
    uint64_t revision{0};
    uint64_t last_submit{0};
    // 后台只持有通知目标：停止或窗口重建后不再向旧句柄投递
    std::shared_ptr<NotifyTarget> target{std::make_shared<NotifyTarget>()};
    std::shared_ptr<IconCache> icons;
    std::unique_ptr<AsyncJob> job;
    std::map<std::wstring, int> stable_order;
    int next_order{0};
    std::unordered_map<std::wstring, std::wstring> name_cache;
    std::unordered_map<std::wstring, ImageRef> fallback_icons;
    std::unordered_map<HWND, WindowIdentity> window_identities;
    bool stopped{false};

    std::shared_ptr<const CatalogSnapshot> Build();
    void Publish(const std::shared_ptr<const CatalogSnapshot>& snapshot);
};

std::shared_ptr<const CatalogSnapshot> WindowCatalog::Impl::Build() {
    EnumContext context;
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&context));

    std::map<std::wstring, GroupBuild> groups;
    const DWORD own_pid = GetCurrentProcessId();
    for (HWND hwnd : context.windows) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || pid == own_pid) {
            continue;
        }
        std::wstring aumid;
        std::wstring exe_path;
        {
            auto& identity = window_identities[hwnd];
            const uint64_t now = GetTickCount64();
            if (identity.pid != pid) {
                identity.pid = pid;
                identity.aumid = ReadAumid(hwnd);
                identity.exe_path = ProcessPath(pid);
                identity.companion = NormalizeWindowIdentity(&identity.exe_path, &identity.aumid);
                identity.aumid_checked_ms = now;
            } else if (!identity.companion && identity.aumid.empty() &&
                       now - identity.aumid_checked_ms >= kAumidRetryMs) {
                // 少数窗口在创建后才写入 AppUserModelID：空结果按低频重试，
                // 既避免每轮跨进程查询，也不会让身份长期停留在路径形态
                identity.aumid = ReadAumid(hwnd);
                identity.aumid_checked_ms = now;
            }
            aumid = identity.aumid;
            exe_path = identity.exe_path;
        }
        std::wstring key = NormalizeAppKey(aumid, exe_path);
        if (key.empty()) {
            // 提权/受保护进程或超长路径取不到身份：按进程+窗口类兜底分组，
            // 宁可显示一个可点击的条目，也不让窗口在任务栏里消失
            key = L"proc:" + std::to_wstring(pid);
            const std::wstring class_name = GetWindowClassName(hwnd);
            if (!class_name.empty()) {
                key += L":" + LowerInvariant(class_name);
            }
        }
        if (key.empty()) {
            continue;
        }
        const std::wstring title = WindowTitle(hwnd);
        auto& group = groups[key];
        if (group.app.key.empty()) {
            group.app.key = key;
            group.app.aumid = aumid;
            // 身份证据统一存规范化路径，配对时只做字符串比较
            group.app.exe_path = exe_path.empty() ? std::wstring() : CanonicalPath(exe_path);
            if (!aumid.empty()) {
                std::wstring& cached = name_cache[L"a|" + aumid];
                if (cached.empty()) {
                    cached = AumidDisplayName(aumid);
                }
                group.app.name = cached;
            }
            if (group.app.name.empty() && !exe_path.empty()) {
                std::wstring& cached = name_cache[L"p|" + exe_path];
                if (cached.empty()) {
                    cached = FileDescription(exe_path);
                    if (cached.empty()) {
                        cached = FileStem(exe_path);
                    }
                }
                group.app.name = cached;
            }
            if (group.app.name.empty()) {
                group.app.name = title;
            }
        }
        RunningWindow window;
        window.hwnd = hwnd;
        window.title = title.empty() ? group.app.name : title;
        group.windows.push_back(std::move(window));
    }

    // 已销毁窗口的身份缓存同步淘汰，长期运行不会按历史窗口数累积
    {
        const std::unordered_set<HWND> seen(context.windows.begin(), context.windows.end());
        for (auto it = window_identities.begin(); it != window_identities.end();) {
            if (seen.find(it->first) == seen.end()) {
                it = window_identities.erase(it);
            } else {
                ++it;
            }
        }
    }

    // 组顺序在应用存活期间保持稳定，不随前台切换重排。
    std::set<std::wstring> alive;
    for (auto& [key, group] : groups) {
        alive.insert(key);
        if (stable_order.find(key) == stable_order.end()) {
            stable_order[key] = next_order++;
        }
        group.app.windows = std::move(group.windows);
    }
    for (auto it = stable_order.begin(); it != stable_order.end();) {
        if (alive.find(it->first) == alive.end()) {
            it = stable_order.erase(it);
        } else {
            ++it;
        }
    }
    // 名称与窗口图标回退缓存同样按存活集合淘汰，否则长期运行会按历史应用数累积
    std::unordered_set<std::wstring> live_names;
    for (const auto& entry : groups) {
        const RunningApp& app = entry.second.app;
        if (!app.aumid.empty()) {
            live_names.insert(L"a|" + app.aumid);
        }
        if (!app.exe_path.empty()) {
            live_names.insert(L"p|" + app.exe_path);
        }
    }
    for (auto it = name_cache.begin(); it != name_cache.end();) {
        if (live_names.find(it->first) == live_names.end()) {
            it = name_cache.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = fallback_icons.begin(); it != fallback_icons.end();) {
        if (alive.find(it->first) == alive.end()) {
            it = fallback_icons.erase(it);
        } else {
            ++it;
        }
    }

    std::vector<GroupBuild*> ordered;
    ordered.reserve(groups.size());
    for (auto& [key, group] : groups) {
        ordered.push_back(&group);
    }
    std::sort(ordered.begin(), ordered.end(), [&](const GroupBuild* left, const GroupBuild* right) {
        return stable_order[left->app.key] < stable_order[right->app.key];
    });

    std::shared_ptr<CatalogSnapshot> snapshot = std::make_shared<CatalogSnapshot>();
    for (GroupBuild* group : ordered) {
        RunningApp& app = group->app;
        if (app.name.empty()) {
            app.name = i18n::Text(i18n::StringId::AppFallbackName);
        }
        const std::wstring icon_key = IconKey(app.exe_path, app.aumid, kShellIconBitmapSize);
        if (icons != nullptr) {
            app.icon = icons->Ensure(icon_key, app.exe_path, app.aumid, kShellIconBitmapSize);
        }
        if (!app.icon) {
            // 无文件图标的窗口（部分打包应用）复用首次提取结果，避免快照因新位图身份反复变化。
            auto found = fallback_icons.find(app.key);
            if (found != fallback_icons.end()) {
                app.icon = found->second;
            } else if (!app.windows.empty()) {
                app.icon = WindowIcon(app.windows.front().hwnd);
                if (app.icon) {
                    fallback_icons.emplace(app.key, app.icon);
                }
            }
        }
        snapshot->apps.push_back(std::move(app));
    }
    return snapshot;
}

void WindowCatalog::Impl::Publish(const std::shared_ptr<const CatalogSnapshot>& snapshot) {
    std::shared_ptr<NotifyTarget> notify_target;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (stopped || snapshot == nullptr) {
            return;
        }
        const bool same =
            current != nullptr && current->apps.size() == snapshot->apps.size() &&
            std::equal(current->apps.begin(), current->apps.end(), snapshot->apps.begin());
        if (same) {
            return;
        }
        auto published = std::make_shared<CatalogSnapshot>(*snapshot);
        published->revision = ++revision;
        current = published;
        notify_target = target;
    }
    if (notify_target != nullptr) {
        notify_target->Post(msg::kCatalogSnapshot, 0, 0, notify_target->generation());
    }
}

WindowCatalog::WindowCatalog() : impl_(std::make_shared<Impl>()) {
    impl_->job = std::make_unique<AsyncJob>();
}

WindowCatalog::~WindowCatalog() {
    Stop();
}

void WindowCatalog::Start(HWND notify, std::shared_ptr<IconCache> icons) {
    if (!impl_ || !impl_->job) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->target->Bind(notify, NotifyTarget::NextGeneration());
        impl_->icons = std::move(icons);
    }
    Refresh(true);
}

void WindowCatalog::Stop() {
    if (!impl_ || impl_->stopped) {
        return;
    }
    RequestStop();
    WaitStopped(2000);
}

void WindowCatalog::RequestStop() {
    if (!impl_ || impl_->stopped) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->stopped = true;
        impl_->target->Revoke();
    }
    if (impl_->job) {
        impl_->job->RequestStop();
    }
}

void WindowCatalog::WaitStopped(unsigned timeout_ms) {
    if (impl_ && impl_->job) {
        impl_->job->JoinFor(timeout_ms);
    }
}

void WindowCatalog::Refresh(bool force) {
    if (!impl_ || !impl_->job || impl_->stopped) {
        return;
    }
    const uint64_t now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!force && now - impl_->last_submit < kPollIntervalMs) {
            return;
        }
        impl_->last_submit = now;
    }
    auto self = impl_;
    impl_->job->SubmitRefresh([self]() {
        const auto snapshot = self->Build();
        self->Publish(snapshot);
    });
}

std::shared_ptr<const CatalogSnapshot> WindowCatalog::Current() const {
    if (!impl_) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->current;
}

}  // namespace gw

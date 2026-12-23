#include "platform/shell/shell_icon.h"

#include "platform/imaging/image_decode.h"
#include "base/log.h"
#include "base/win_util.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <algorithm>

namespace gw {
namespace {

using Microsoft::WRL::ComPtr;

std::wstring LowerInvariant(std::wstring value) {
    if (!value.empty()) {
        CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    }
    return value;
}

ComPtr<IShellItemImageFactory> CreateImageFactory(const std::wstring& parsing_name) {
    ComPtr<IShellItemImageFactory> factory;
    if (parsing_name.empty()) {
        return factory;
    }
    if (FAILED(SHCreateItemFromParsingName(parsing_name.c_str(), nullptr,
                                           IID_PPV_ARGS(&factory)))) {
        factory.Reset();
    }
    return factory;
}

}  // namespace

std::wstring IconKey(const std::wstring& source, const std::wstring& aumid, int size) {
    std::wstring key = aumid.empty() ? L"p|" : L"a|";
    key += LowerInvariant(aumid.empty() ? source : aumid);
    key.push_back(L'|');
    key += std::to_wstring(size);
    return key;
}

ImageRef ExtractHIconImage(HICON icon, int size) {
    if (icon == nullptr || size <= 0) {
        return nullptr;
    }
    return image::DecodeHIcon(icon, size);
}

ImageRef ExtractShellIcon(const std::wstring& source, const std::wstring& aumid, int size) {
    const int request = std::max(16, size);
    if (!aumid.empty()) {
        const std::wstring apps_folder = L"shell:AppsFolder\\" + aumid;
        if (ComPtr<IShellItemImageFactory> factory = CreateImageFactory(apps_folder)) {
            HBITMAP bitmap = nullptr;
            const SIZE desired{request, request};
            if (SUCCEEDED(factory->GetImage(
                    desired, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bitmap)) &&
                bitmap != nullptr) {
                ImageRef image = image::DecodeHBitmap(bitmap, request);
                DeleteObject(bitmap);
                if (image) {
                    return image;
                }
            }
        }
    }
    if (!source.empty()) {
        if (ComPtr<IShellItemImageFactory> factory = CreateImageFactory(source)) {
            HBITMAP bitmap = nullptr;
            const SIZE desired{request, request};
            if (SUCCEEDED(factory->GetImage(
                    desired, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bitmap)) &&
                bitmap != nullptr) {
                ImageRef image = image::DecodeHBitmap(bitmap, request);
                DeleteObject(bitmap);
                if (image) {
                    return image;
                }
            }
        }
        SHFILEINFOW info{};
        if (SHGetFileInfoW(source.c_str(), 0, &info, sizeof(info),
                           SHGFI_ICON | SHGFI_LARGEICON) &&
            info.hIcon != nullptr) {
            ImageRef image = ExtractHIconImage(info.hIcon, request);
            DestroyIcon(info.hIcon);
            if (image) {
                return image;
            }
        }
    }
    return nullptr;
}

}  // namespace gw

#include "platform/imaging/image_decode.h"

#include "base/log.h"
#include "base/win_util.h"

#include <wincodec.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>

namespace gw::image {
namespace {

using Microsoft::WRL::ComPtr;

std::atomic<unsigned> g_wic_creations{0};

IWICImagingFactory* SharedWicFactory() {
    // 进程级单例：WIC 工厂创建开销大且可跨线程共享。
    // 故意不析构单例，避免工作线程退出与 COM 反初始化顺序冲突。
    static IWICImagingFactory* factory = []() -> IWICImagingFactory* {
        IWICImagingFactory* created = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&created)))) {
            g_wic_creations.fetch_add(1);
            return created;
        }
        return nullptr;
    }();
    return factory;
}

bool SourceToImage(IWICImagingFactory* factory,
                   IWICBitmapSource* source,
                   int max_dimension,
                   ImageRef* out) {
    if (factory == nullptr || source == nullptr || out == nullptr) {
        return false;
    }
    UINT width = 0;
    UINT height = 0;
    if (FAILED(source->GetSize(&width, &height)) || width == 0 || height == 0) {
        return false;
    }

    ComPtr<IWICBitmapSource> staged = source;
    if (max_dimension > 0 &&
        (width > static_cast<UINT>(max_dimension) || height > static_cast<UINT>(max_dimension))) {
        const double scale = static_cast<double>(max_dimension) /
                             static_cast<double>(std::max(width, height));
        const UINT target_width = std::max(1u, static_cast<UINT>(width * scale + 0.5));
        const UINT target_height = std::max(1u, static_cast<UINT>(height * scale + 0.5));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(source, target_width, target_height,
                                         WICBitmapInterpolationModeFant))) {
            staged = scaler;
            width = target_width;
            height = target_height;
        }
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) || !converter ||
        FAILED(converter->Initialize(staged.Get(), GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const UINT stride = width * 4;
    std::vector<std::uint8_t> pixels(static_cast<size_t>(stride) * height);
    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()),
                                     pixels.data()))) {
        return false;
    }
    *out = MakeImageRef(static_cast<int>(width), static_cast<int>(height), std::move(pixels));
    return *out != nullptr;
}

bool BuildDibBytes(const std::uint8_t* bgra,
                   UINT width,
                   UINT height,
                   bool premultiplied,
                   std::vector<std::uint8_t>* out) {
    if (bgra == nullptr || out == nullptr || width == 0 || height == 0) {
        return false;
    }
    const size_t header_size = sizeof(BITMAPINFOHEADER);
    const size_t row = static_cast<size_t>(width) * 4;
    out->assign(header_size + row * height, 0);
    auto* header = reinterpret_cast<BITMAPINFOHEADER*>(out->data());
    header->biSize = sizeof(BITMAPINFOHEADER);
    header->biWidth = static_cast<LONG>(width);
    header->biHeight = static_cast<LONG>(height);
    header->biPlanes = 1;
    header->biBitCount = 32;
    header->biCompression = BI_RGB;
    header->biSizeImage = static_cast<DWORD>(row * height);
    std::uint8_t* destination = out->data() + header_size;
    for (UINT y = 0; y < height; ++y) {
        const std::uint8_t* source_row = bgra + static_cast<size_t>(y) * row;
        std::uint8_t* target_row = destination + static_cast<size_t>(height - 1 - y) * row;
        std::memcpy(target_row, source_row, row);
        for (UINT x = 0; x < width; ++x) {
            const std::uint8_t alpha = source_row[x * 4 + 3];
            if (premultiplied && alpha != 0 && alpha != 255) {
                const UINT blue = source_row[x * 4 + 0];
                const UINT green = source_row[x * 4 + 1];
                const UINT red = source_row[x * 4 + 2];
                target_row[x * 4 + 0] = static_cast<std::uint8_t>(blue * 255 / alpha);
                target_row[x * 4 + 1] = static_cast<std::uint8_t>(green * 255 / alpha);
                target_row[x * 4 + 2] = static_cast<std::uint8_t>(red * 255 / alpha);
            }
            // CF_DIB 消费方普遍按不透明处理，Alpha 置满避免透明像素被当成黑色。
            target_row[x * 4 + 3] = 255;
        }
    }
    return true;
}

bool SaveBitmapSourceToPng(IWICImagingFactory* factory,
                           IWICBitmapSource* source,
                           const std::wstring& path) {
    if (factory == nullptr || source == nullptr || path.empty()) {
        return false;
    }
    const std::wstring folder = path.substr(0, path.find_last_of(L"\\/"));
    if (!folder.empty()) {
        EnsureDirectory(folder);
    }
    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream)) || !stream ||
        FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) {
        return false;
    }
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) || !encoder ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
        return false;
    }
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr)) || !frame ||
        FAILED(frame->Initialize(nullptr))) {
        return false;
    }
    UINT width = 0;
    UINT height = 0;
    source->GetSize(&width, &height);
    frame->SetSize(width, height);
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppPBGRA;
    frame->SetPixelFormat(&format);
    if (FAILED(frame->WriteSource(source, nullptr)) || FAILED(frame->Commit()) ||
        FAILED(encoder->Commit())) {
        DeleteFileW(path.c_str());
        return false;
    }
    return true;
}

}  // namespace

ImageRef DecodeBytes(const std::vector<std::uint8_t>& bytes, int max_dimension) {
    if (bytes.empty()) {
        return nullptr;
    }
    IWICImagingFactory* factory = SharedWicFactory();
    if (!factory) {
        return nullptr;
    }
    ComPtr<IStream> stream(
        SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
    if (!stream) {
        return nullptr;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                &decoder)) ||
        !decoder) {
        return nullptr;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        return nullptr;
    }
    ImageRef image;
    SourceToImage(factory, frame.Get(), max_dimension, &image);
    return image;
}

ImageRef DecodeFile(const std::wstring& path, int max_dimension) {
    IWICImagingFactory* factory = SharedWicFactory();
    if (!factory || path.empty()) {
        return nullptr;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, &decoder)) ||
        !decoder) {
        return nullptr;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        return nullptr;
    }
    ImageRef image;
    SourceToImage(factory, frame.Get(), max_dimension, &image);
    return image;
}

bool ReadFileSize(const std::wstring& path, int* width, int* height) {
    if (width == nullptr || height == nullptr || path.empty()) {
        return false;
    }
    IWICImagingFactory* factory = SharedWicFactory();
    if (!factory) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, &decoder)) ||
        !decoder) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        return false;
    }
    UINT image_width = 0;
    UINT image_height = 0;
    if (FAILED(frame->GetSize(&image_width, &image_height)) || image_width == 0 ||
        image_height == 0) {
        return false;
    }
    *width = static_cast<int>(image_width);
    *height = static_cast<int>(image_height);
    return true;
}

ImageRef DecodeHBitmap(HBITMAP bitmap, int max_dimension) {
    if (bitmap == nullptr) {
        return nullptr;
    }
    IWICImagingFactory* factory = SharedWicFactory();
    if (!factory) {
        return nullptr;
    }
    ComPtr<IWICBitmap> wic_bitmap;
    if (FAILED(factory->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapUsePremultipliedAlpha,
                                                &wic_bitmap)) ||
        !wic_bitmap) {
        return nullptr;
    }
    ImageRef image;
    SourceToImage(factory, wic_bitmap.Get(), max_dimension, &image);
    return image;
}

ImageRef DecodeHIcon(HICON icon, int max_dimension) {
    if (icon == nullptr) {
        return nullptr;
    }
    IWICImagingFactory* factory = SharedWicFactory();
    if (!factory) {
        return nullptr;
    }
    ComPtr<IWICBitmap> wic_bitmap;
    if (FAILED(factory->CreateBitmapFromHICON(icon, &wic_bitmap)) || !wic_bitmap) {
        return nullptr;
    }
    ImageRef image;
    SourceToImage(factory, wic_bitmap.Get(), max_dimension, &image);
    return image;
}

bool DibPixelLayout(const void* dib, std::size_t size, std::size_t* pixel_offset,
                    unsigned* bytes_per_pixel, bool* has_alpha) {
    if (dib == nullptr || size < sizeof(BITMAPINFOHEADER) || pixel_offset == nullptr ||
        bytes_per_pixel == nullptr || has_alpha == nullptr) {
        return false;
    }
    const auto* header = static_cast<const BITMAPINFOHEADER*>(dib);
    if (header->biSize < sizeof(BITMAPINFOHEADER) || header->biSize > size ||
        header->biWidth <= 0 || header->biHeight == 0) {
        return false;
    }
    if (header->biBitCount != 24 && header->biBitCount != 32) {
        return false;
    }
    if (header->biCompression == BI_RGB) {
        *pixel_offset = header->biSize;
        *bytes_per_pixel = header->biBitCount / 8;
        *has_alpha = false;
        return true;
    }
    // GDI+、Office 与部分浏览器复制图片时使用 32 位 BI_BITFIELDS。
    // 只接受与 BGRA 内存序一致的通道掩码；其它掩码布局仍交给 PNG 通道。
    if (header->biCompression != BI_BITFIELDS || header->biBitCount != 32) {
        return false;
    }
    std::size_t mask_offset = 0;
    std::size_t pixels = 0;
    bool alpha = false;
    if (header->biSize >= sizeof(BITMAPV4HEADER)) {
        mask_offset = 40;
        pixels = header->biSize;
        const auto mask_at = [&](std::size_t index) {
            std::uint32_t value = 0;
            std::memcpy(&value, static_cast<const std::uint8_t*>(dib) + mask_offset + index * 4,
                        sizeof(value));
            return value;
        };
        if (mask_at(0) != 0x00FF0000u || mask_at(1) != 0x0000FF00u ||
            mask_at(2) != 0x000000FFu) {
            return false;
        }
        const std::uint32_t alpha_mask = mask_at(3);
        if (alpha_mask == 0xFF000000u) {
            alpha = true;
        } else if (alpha_mask != 0) {
            return false;
        }
    } else if (header->biSize == sizeof(BITMAPINFOHEADER)) {
        // 40 字节头：3 个通道掩码紧跟在头之后，像素数据再往后；
        // 不能把紧随其后的像素字节误判为第 4 个掩码。
        mask_offset = header->biSize;
        pixels = mask_offset + 12;
        if (size < pixels) {
            return false;
        }
        const auto mask_at = [&](std::size_t index) {
            std::uint32_t value = 0;
            std::memcpy(&value, static_cast<const std::uint8_t*>(dib) + mask_offset + index * 4,
                        sizeof(value));
            return value;
        };
        if (mask_at(0) != 0x00FF0000u || mask_at(1) != 0x0000FF00u ||
            mask_at(2) != 0x000000FFu) {
            return false;
        }
    } else {
        return false;
    }
    *pixel_offset = pixels;
    *bytes_per_pixel = 4;
    *has_alpha = alpha;
    return true;
}

ImageRef DecodeDib(const void* dib, std::size_t size, int max_dimension) {
    std::size_t pixel_offset = 0;
    unsigned bytes_per_pixel = 0;
    bool has_alpha = false;
    if (!DibPixelLayout(dib, size, &pixel_offset, &bytes_per_pixel, &has_alpha)) {
        return nullptr;
    }
    const auto* header = static_cast<const BITMAPINFOHEADER*>(dib);
    const UINT width = static_cast<UINT>(header->biWidth);
    const UINT height = static_cast<UINT>(header->biHeight > 0 ? header->biHeight
                                                               : -header->biHeight);
    const bool bottom_up = header->biHeight > 0;
    const size_t source_stride = ((static_cast<size_t>(width) * bytes_per_pixel + 3) / 4) * 4;
    const size_t required = pixel_offset + source_stride * height;
    if (size < required || width == 0 || height == 0) {
        return nullptr;
    }
    const auto* pixels = static_cast<const std::uint8_t*>(dib) + pixel_offset;
    std::vector<std::uint8_t> bgra(static_cast<size_t>(width) * height * 4);
    for (UINT y = 0; y < height; ++y) {
        const UINT source_y = bottom_up ? (height - 1 - y) : y;
        const std::uint8_t* row = pixels + static_cast<size_t>(source_y) * source_stride;
        std::uint8_t* target = bgra.data() + static_cast<size_t>(y) * width * 4;
        for (UINT x = 0; x < width; ++x) {
            const std::uint8_t blue = row[x * bytes_per_pixel + 0];
            const std::uint8_t green = row[x * bytes_per_pixel + 1];
            const std::uint8_t red = row[x * bytes_per_pixel + 2];
            target[x * 4 + 0] = blue;
            target[x * 4 + 1] = green;
            target[x * 4 + 2] = red;
            target[x * 4 + 3] = has_alpha ? row[x * bytes_per_pixel + 3] : 255;
        }
    }
    IWICImagingFactory* factory = SharedWicFactory();
    if (!factory) {
        return nullptr;
    }
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGRA,
                                               width * 4,
                                               static_cast<UINT>(bgra.size()), bgra.data(),
                                               &bitmap)) ||
        !bitmap) {
        return nullptr;
    }
    ImageRef image;
    SourceToImage(factory, bitmap.Get(), max_dimension, &image);
    return image;
}

bool SavePngFromDib(const std::wstring& path, const void* dib, std::size_t size) {
    std::size_t pixel_offset = 0;
    unsigned bpp = 0;
    bool has_alpha = false;
    if (!DibPixelLayout(dib, size, &pixel_offset, &bpp, &has_alpha)) {
        return false;
    }
    const auto* header = static_cast<const BITMAPINFOHEADER*>(dib);
    const UINT width = static_cast<UINT>(header->biWidth);
    const UINT height = static_cast<UINT>(header->biHeight > 0 ? header->biHeight
                                                               : -header->biHeight);
    const bool bottom_up = header->biHeight > 0;
    const size_t stride = ((static_cast<size_t>(width) * bpp + 3) / 4) * 4;
    if (size < pixel_offset + stride * height) {
        return false;
    }
    const auto* pixels = static_cast<const std::uint8_t*>(dib) + pixel_offset;
    std::vector<std::uint8_t> bgra(static_cast<size_t>(width) * height * 4);
    for (UINT y = 0; y < height; ++y) {
        const UINT source_y = bottom_up ? (height - 1 - y) : y;
        const std::uint8_t* row = pixels + static_cast<size_t>(source_y) * stride;
        std::uint8_t* target = bgra.data() + static_cast<size_t>(y) * width * 4;
        for (UINT x = 0; x < width; ++x) {
            target[x * 4 + 0] = row[x * bpp + 0];
            target[x * 4 + 1] = row[x * bpp + 1];
            target[x * 4 + 2] = row[x * bpp + 2];
            target[x * 4 + 3] = has_alpha ? row[x * bpp + 3] : 255;
        }
    }
    IWICImagingFactory* factory = SharedWicFactory();
    if (!factory) {
        return false;
    }
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGRA,
                                               width * 4,
                                               static_cast<UINT>(bgra.size()), bgra.data(),
                                               &bitmap)) ||
        !bitmap) {
        return false;
    }
    return SaveBitmapSourceToPng(factory, bitmap.Get(), path);
}

bool PngFileToDibBytes(const std::wstring& path, std::vector<std::uint8_t>* out) {
    if (out == nullptr) {
        return false;
    }
    IWICImagingFactory* factory = SharedWicFactory();
    if (!factory || path.empty()) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, &decoder)) ||
        !decoder) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        return false;
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) || !converter ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return false;
    }
    UINT width = 0;
    UINT height = 0;
    converter->GetSize(&width, &height);
    std::vector<std::uint8_t> pixels(static_cast<size_t>(width) * height * 4);
    if (FAILED(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(pixels.size()),
                                     pixels.data()))) {
        return false;
    }
    return BuildDibBytes(pixels.data(), width, height, true, out);
}

bool ConvertFileToPng(const std::wstring& source, const std::wstring& destination) {
    if (source.empty() || destination.empty()) {
        return false;
    }
    IWICImagingFactory* factory = SharedWicFactory();
    if (!factory) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(source.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, &decoder)) ||
        !decoder) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        return false;
    }
    return SaveBitmapSourceToPng(factory, frame.Get(), destination);
}

unsigned WicFactoryCreationCount() {
    return g_wic_creations.load();
}

}  // namespace gw::image

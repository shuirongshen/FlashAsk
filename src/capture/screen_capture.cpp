#include "capture/screen_capture.h"

#include <algorithm>
#include <cmath>

#ifdef _WIN32
#include "platform/win_raii.h"
#include <objbase.h>
#include <objidl.h>
#include <wincodec.h>
#include <shellapi.h>
#endif

namespace flashask::capture {

std::string Base64Encode(const uint8_t* data, size_t len) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!data || len == 0) return {};

    std::string out;
    out.reserve(((len + 2) / 3) * 4);

    size_t i = 0;
    while (i + 3 <= len) {
        uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8) |
                     (static_cast<uint32_t>(data[i + 2]));
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out.push_back(kTable[v & 0x3F]);
        i += 3;
    }

    size_t rem = len - i;
    if (rem == 1) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8);
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}


std::vector<uint8_t> Base64Decode(std::string_view input) {
    static constexpr int8_t kDec[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::vector<uint8_t> out;
    out.reserve((input.size() * 3) / 4);
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char ch : input) {
        if (ch == '=') break;
        int8_t d = kDec[ch];
        if (d < 0) continue;
        val = (val << 6) | static_cast<uint32_t>(d);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

Dimensions ComputeFitDimensions(int src_w, int src_h, int max_edge) {
    if (src_w <= 0 || src_h <= 0) return {0, 0};
    int longest = std::max(src_w, src_h);
    if (longest <= max_edge) return {src_w, src_h};
    double scale = static_cast<double>(max_edge) / static_cast<double>(longest);
    return {
        std::max(1, static_cast<int>(std::lround(src_w * scale))),
        std::max(1, static_cast<int>(std::lround(src_h * scale)))
    };
}

// --- PendingCaptureState ---

uint64_t PendingCaptureState::BeginAsyncCapture(int raw_width, int raw_height) {
    ++generation_;
    encoding_ = true;
    send_waiting_ = false;
    raw_width_ = raw_width;
    raw_height_ = raw_height;
    if (has_auto_capture_ && !ready_images_.empty()) {
        ready_images_.erase(ready_images_.begin());
    }
    has_auto_capture_ = false;
    return generation_;
}

bool PendingCaptureState::CompleteAsyncCapture(uint64_t generation,
                                               std::optional<ImageAttachment> encoded) {
    if (generation != generation_) {
        return false;  // Stale or cancelled generation
    }
    encoding_ = false;
    if (encoded.has_value()) {
        if (ready_images_.size() >= kMaxImages) {
            ready_images_.pop_back();
        }
        ready_images_.insert(ready_images_.begin(), std::move(*encoded));
        has_auto_capture_ = true;
    }
    bool should_send = send_waiting_;
    send_waiting_ = false;
    return should_send;
}

void PendingCaptureState::SetReadyImage(ImageAttachment img) {
    ++generation_;
    encoding_ = false;
    send_waiting_ = false;
    raw_width_ = img.width;
    raw_height_ = img.height;
    ready_images_.clear();
    ready_images_.push_back(std::move(img));
    has_auto_capture_ = true;
}

bool PendingCaptureState::AddReadyImage(ImageAttachment img) {
    if (ready_images_.size() >= kMaxImages) return false;
    raw_width_ = img.width;
    raw_height_ = img.height;
    ready_images_.push_back(std::move(img));
    return true;
}

void PendingCaptureState::RemoveReadyImage(size_t index) {
    if (index >= ready_images_.size()) return;
    ready_images_.erase(ready_images_.begin() + static_cast<ptrdiff_t>(index));
    if (index == 0 && has_auto_capture_) {
        has_auto_capture_ = false;
    }
    if (ready_images_.empty()) {
        raw_width_ = 0;
        raw_height_ = 0;
    }
}

void PendingCaptureState::Clear() {
    ++generation_;
    encoding_ = false;
    send_waiting_ = false;
    has_auto_capture_ = false;
    raw_width_ = 0;
    raw_height_ = 0;
    ready_images_.clear();
}

bool PendingCaptureState::RequestSendWaitIfEncoding() {
    if (encoding_) {
        send_waiting_ = true;
        return true;
    }
    return false;
}

std::optional<ImageAttachment> PendingCaptureState::TakeReadyImage() {
    if (ready_images_.empty()) return std::nullopt;
    ImageAttachment out = std::move(ready_images_.front());
    ready_images_.clear();
    has_auto_capture_ = false;
    raw_width_ = 0;
    raw_height_ = 0;
    send_waiting_ = false;
    return out;
}

std::vector<ImageAttachment> PendingCaptureState::TakeReadyImages() {
    std::vector<ImageAttachment> out = std::move(ready_images_);
    ready_images_.clear();
    has_auto_capture_ = false;
    raw_width_ = 0;
    raw_height_ = 0;
    send_waiting_ = false;
    return out;
}

#ifdef _WIN32

namespace {

using platform::ComPtr;

bool EncodeWicToMemory(IWICImagingFactory* factory,
                       IWICBitmapSource* source,
                       const GUID& container_format,
                       float jpeg_quality,
                       std::vector<uint8_t>& out_bytes) {
    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.Put()))) return false;

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(container_format, nullptr, encoder.Put()))) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(frame.Put(), props.Put()))) return false;

    if (IsEqualGUID(container_format, GUID_ContainerFormatJpeg) && props) {
        PROPBAG2 opt{};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT var{};
        VariantInit(&var);
        var.vt = VT_R4;
        var.fltVal = jpeg_quality;
        props->Write(1, &opt, &var);
    }

    if (FAILED(frame->Initialize(props.Get()))) return false;
    if (FAILED(frame->WriteSource(source, nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    if (FAILED(encoder->Commit())) return false;

    HGLOBAL hglobal = nullptr;
    if (FAILED(GetHGlobalFromStream(stream.Get(), &hglobal)) || !hglobal) return false;
    SIZE_T size = GlobalSize(hglobal);
    if (size == 0) return false;

    void* ptr = GlobalLock(hglobal);
    if (!ptr) return false;
    out_bytes.assign(static_cast<const uint8_t*>(ptr), static_cast<const uint8_t*>(ptr) + size);
    GlobalUnlock(hglobal);
    return true;
}

struct ScopedComInit {
    bool should_uninit = false;
    ScopedComInit() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        should_uninit = (hr == S_OK || hr == S_FALSE);
    }
    ~ScopedComInit() {
        if (should_uninit) CoUninitialize();
    }
};

}  // namespace

RawScreenBitmap ScreenCapture::CaptureRawFullScreen() {
    // Capture the full active monitor (where cursor resides) synchronously BEFORE window show.
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT rect{};
    if (mon && GetMonitorInfoW(mon, &mi)) {
        rect = mi.rcMonitor;
    } else {
        rect.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
        rect.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        rect.right = rect.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
        rect.bottom = rect.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    }

    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return {};

    platform::ScopedWindowDC screen_dc(nullptr);
    if (!screen_dc) return {};

    platform::UniqueMemDC mem_dc(CreateCompatibleDC(screen_dc.Get()));
    if (!mem_dc) return {};

    HBITMAP hbm = CreateCompatibleBitmap(screen_dc.Get(), width, height);
    if (!hbm) return {};

    HGDIOBJ old_obj = SelectObject(mem_dc.Get(), hbm);
    // Standard SRCCOPY respects Windows protected content / DRM surfaces.
    BOOL ok = BitBlt(mem_dc.Get(), 0, 0, width, height, screen_dc.Get(), rect.left, rect.top, SRCCOPY);
    SelectObject(mem_dc.Get(), old_obj);
    if (!ok) {
        DeleteObject(hbm);
        return {};
    }
    return RawScreenBitmap(hbm, width, height);
}

HBITMAP ScreenCapture::CreateThumbnailBitmap(HBITMAP src, int src_w, int src_h, int max_w, int max_h) {
    if (!src || src_w <= 0 || src_h <= 0 || max_w <= 0 || max_h <= 0) return nullptr;
    double sx = static_cast<double>(max_w) / static_cast<double>(src_w);
    double sy = static_cast<double>(max_h) / static_cast<double>(src_h);
    double scale = std::min(sx, sy);
    int tw = std::max(1, static_cast<int>(std::lround(src_w * scale)));
    int th = std::max(1, static_cast<int>(std::lround(src_h * scale)));

    platform::ScopedWindowDC screen_dc(nullptr);
    if (!screen_dc) return nullptr;
    platform::UniqueMemDC src_dc(CreateCompatibleDC(screen_dc.Get()));
    platform::UniqueMemDC dst_dc(CreateCompatibleDC(screen_dc.Get()));
    if (!src_dc || !dst_dc) return nullptr;

    HBITMAP thumb = CreateCompatibleBitmap(screen_dc.Get(), tw, th);
    if (!thumb) return nullptr;

    HGDIOBJ old_src = SelectObject(src_dc.Get(), src);
    HGDIOBJ old_dst = SelectObject(dst_dc.Get(), thumb);
    SetStretchBltMode(dst_dc.Get(), HALFTONE);
    SetBrushOrgEx(dst_dc.Get(), 0, 0, nullptr);
    StretchBlt(dst_dc.Get(), 0, 0, tw, th, src_dc.Get(), 0, 0, src_w, src_h, SRCCOPY);
    SelectObject(src_dc.Get(), old_src);
    SelectObject(dst_dc.Get(), old_dst);
    return thumb;
}

std::optional<ImageAttachment> ScreenCapture::EncodeHBitmap(HBITMAP hbm) {
    if (!hbm) return std::nullopt;

    ScopedComInit com_guard;

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(factory.Put()));
    if (FAILED(hr) || !factory) return std::nullopt;

    ComPtr<IWICBitmap> wic_bmp;
    if (FAILED(factory->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapIgnoreAlpha, wic_bmp.Put()))) {
        return std::nullopt;
    }

    UINT src_w = 0, src_h = 0;
    if (FAILED(wic_bmp->GetSize(&src_w, &src_h)) || src_w == 0 || src_h == 0) {
        return std::nullopt;
    }

    // Cap long edge at 1920 px to preserve fine text, code, and math clarity.
    Dimensions target = ComputeFitDimensions(static_cast<int>(src_w), static_cast<int>(src_h), 1920);
    ComPtr<IWICBitmapSource> source_to_encode;
    if (target.width != static_cast<int>(src_w) || target.height != static_cast<int>(src_h)) {
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(scaler.Put())) &&
            SUCCEEDED(scaler->Initialize(
                wic_bmp.Get(),
                static_cast<UINT>(target.width),
                static_cast<UINT>(target.height),
                WICBitmapInterpolationModeFant))) {
            scaler->QueryInterface(IID_PPV_ARGS(source_to_encode.Put()));
        }
    }
    if (!source_to_encode) {
        wic_bmp->QueryInterface(IID_PPV_ARGS(source_to_encode.Put()));
        target = {static_cast<int>(src_w), static_cast<int>(src_h)};
    }

    // Prefer lossless PNG for UI/code/formula sharpness; fall back to JPEG 0.90 if >3.5 MiB.
    std::vector<uint8_t> bytes;
    std::string mime = "image/png";
    if (!EncodeWicToMemory(factory.Get(), source_to_encode.Get(), GUID_ContainerFormatPng, 1.0f, bytes) ||
        bytes.size() > 3500000) {
        std::vector<uint8_t> jpg_bytes;
        if (EncodeWicToMemory(factory.Get(), source_to_encode.Get(), GUID_ContainerFormatJpeg, 0.90f, jpg_bytes) &&
            (bytes.empty() || jpg_bytes.size() < bytes.size())) {
            bytes = std::move(jpg_bytes);
            mime = "image/jpeg";
        }
    }

    if (bytes.empty()) return std::nullopt;

    ImageAttachment att;
    att.mime_type = std::move(mime);
    att.width = target.width;
    att.height = target.height;
    att.raw_bytes = bytes.size();
    att.base64_data = Base64Encode(bytes.data(), bytes.size());
    return att;
}

std::optional<ImageAttachment> ScreenCapture::CaptureFromClipboard(HWND owner_hwnd) {
    if (!IsClipboardFormatAvailable(CF_BITMAP)) return std::nullopt;
    if (!OpenClipboard(owner_hwnd)) return std::nullopt;

    std::optional<ImageAttachment> result;
    HBITMAP hbm = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
    if (hbm) {
        result = EncodeHBitmap(hbm);
    }
    CloseClipboard();
    return result;
}

std::optional<ImageAttachment> ScreenCapture::EncodeFromFile(const std::wstring& file_path) {
    if (file_path.empty()) return std::nullopt;

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.Put()))) || !factory) {
        return std::nullopt;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(
            file_path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, decoder.Put())) || !decoder) {
        return std::nullopt;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.Put())) || !frame) return std::nullopt;

    UINT src_w = 0, src_h = 0;
    if (FAILED(frame->GetSize(&src_w, &src_h)) || src_w == 0 || src_h == 0) return std::nullopt;

    Dimensions target = ComputeFitDimensions(static_cast<int>(src_w), static_cast<int>(src_h), 1920);
    IWICBitmapSource* source = frame.Get();
    ComPtr<IWICBitmapScaler> scaler;
    if (target.width != static_cast<int>(src_w) || target.height != static_cast<int>(src_h)) {
        if (SUCCEEDED(factory->CreateBitmapScaler(scaler.Put())) && scaler &&
            SUCCEEDED(scaler->Initialize(
                frame.Get(),
                static_cast<UINT>(target.width),
                static_cast<UINT>(target.height),
                WICBitmapInterpolationModeFant))) {
            source = scaler.Get();
        } else {
            target = {static_cast<int>(src_w), static_cast<int>(src_h)};
        }
    }

    std::vector<uint8_t> bytes;
    std::string mime = "image/png";
    if (!EncodeWicToMemory(factory.Get(), source, GUID_ContainerFormatPng, 1.0f, bytes) ||
        bytes.size() > 3500000) {
        std::vector<uint8_t> jpg_bytes;
        if (EncodeWicToMemory(factory.Get(), source, GUID_ContainerFormatJpeg, 0.90f, jpg_bytes) &&
            (bytes.empty() || jpg_bytes.size() < bytes.size())) {
            bytes = std::move(jpg_bytes);
            mime = "image/jpeg";
        }
    }
    if (bytes.empty()) return std::nullopt;

    ImageAttachment att;
    att.mime_type = std::move(mime);
    att.width = target.width;
    att.height = target.height;
    att.raw_bytes = bytes.size();
    att.base64_data = Base64Encode(bytes.data(), bytes.size());
    return att;
}

std::vector<ImageAttachment> ScreenCapture::CaptureFilesFromClipboard(HWND owner_hwnd, size_t max_count) {
    std::vector<ImageAttachment> out;
    if (max_count == 0 || !IsClipboardFormatAvailable(CF_HDROP)) return out;
    if (!OpenClipboard(owner_hwnd)) return out;

    std::vector<std::wstring> paths;
    HDROP hdrop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
    if (hdrop) {
        UINT count = DragQueryFileW(hdrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count && paths.size() < max_count; ++i) {
            UINT len = DragQueryFileW(hdrop, i, nullptr, 0);
            if (len > 0 && len < 4096) {
                std::wstring p(len, L'\0');
                DragQueryFileW(hdrop, i, p.data(), len + 1);
                paths.push_back(std::move(p));
            }
        }
    }
    CloseClipboard();

    for (const auto& p : paths) {
        if (out.size() >= max_count) break;
        auto img = EncodeFromFile(p);
        if (img.has_value()) out.push_back(std::move(*img));
    }
    return out;
}

#endif

}  // namespace flashask::capture

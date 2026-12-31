#include "IconScreenCapture.hpp"
#include "ScreenCapture.hpp"
#include "ScopeExit.hpp"
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <stdexcept>

namespace pubg {
using Microsoft::WRL::ComPtr;

namespace {
float halfToFloat(std::uint16_t h) noexcept {
    const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000u) << 16;
    const std::uint32_t exp = (h >> 10) & 0x1Fu;
    const std::uint32_t mant = h & 0x03FFu;
    std::uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            std::uint32_t m = mant;
            std::uint32_t e = 127 - 14;
            while ((m & 0x0400u) == 0) {
                m <<= 1;
                --e;
            }
            m &= 0x03FFu;
            bits = sign | (e << 23) | (m << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + (127 - 15)) << 23) | (mant << 13);
    }
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

const std::vector<float>& halfFloatLut() {
    static const auto lut = [] {
        std::vector<float> table(65536);
        for (std::size_t i = 0; i < table.size(); ++i) {
            table[i] = halfToFloat(static_cast<std::uint16_t>(i));
        }
        return table;
    }();
    return lut;
}
} // namespace

cv::Mat iconSrgbFromScRgb(const cv::Mat& rgbaHalf, float sdrWhiteScale) {
    CV_Assert(rgbaHalf.type() == CV_16FC4 && sdrWhiteScale > 0);
    static const auto srgb = [] {
        std::array<uchar, 8193> lut{};
        for (size_t i = 0; i < lut.size(); ++i) {
            const double x = double(i) / (lut.size() - 1);
            lut[i] = cv::saturate_cast<uchar>(255 * (x <= 0.0031308 ? 12.92*x : 1.055*std::pow(x, 1/2.4)-0.055));
        }
        return lut;
    }();
    const float* fp16_lut = halfFloatLut().data();
    const float invWhite = 1.0f / sdrWhiteScale;
    struct CachedDirectLut {
        float white_scale = -1.0f;
        std::uint16_t knee = 0;
        std::array<uchar, 0x7C00> lut{};
    };
    thread_local CachedDirectLut direct_cache;
    if (direct_cache.white_scale != sdrWhiteScale) {
        std::uint16_t knee = 0;
        for (std::uint32_t h = 0; h < direct_cache.lut.size(); ++h) {
            const float v = fp16_lut[h] * invWhite;
            if (v <= 0.9f) {
                knee = static_cast<std::uint16_t>(h);
            }
            const float clamped = std::clamp(v, 0.0f, 1.0f);
            direct_cache.lut[h] = srgb[static_cast<std::size_t>(clamped * 8192.0f + 0.5f)];
        }
        direct_cache.knee = knee;
        direct_cache.white_scale = sdrWhiteScale;
    }
    const std::uint16_t knee = direct_cache.knee;
    const uchar* direct_lut = direct_cache.lut.data();
    cv::Mat bgr(rgbaHalf.size(), CV_8UC3);
    for (int y = 0; y < rgbaHalf.rows; ++y) {
        const auto* src = reinterpret_cast<const std::uint16_t*>(rgbaHalf.ptr(y));
        auto* out = bgr.ptr<cv::Vec3b>(y);
        for (int x = 0; x < rgbaHalf.cols; ++x) {
            const std::uint16_t hr = src[x * 4 + 0];
            const std::uint16_t hg = src[x * 4 + 1];
            const std::uint16_t hb = src[x * 4 + 2];
            if (hr <= knee && hg <= knee && hb <= knee) {
                out[x] = cv::Vec3b(direct_lut[hb], direct_lut[hg], direct_lut[hr]);
                continue;
            }
            const float r = fp16_lut[hr] * invWhite;
            const float g = fp16_lut[hg] * invWhite;
            const float b = fp16_lut[hb] * invWhite;
            const float rgb[3] = {r, g, b};
            // Preserve SDR midtones and hue. Roll off only the brightest tenth and HDR highlights.
            const float peak = std::max({r, g, b});
            const float gain = peak > 0.9f ? (1.f - 0.01f / (peak - 0.8f)) / peak : 1.f;
            for (int c = 0; c < 3; ++c) {
                const float v = rgb[2 - c] * gain;
                const float clamped = std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f;
                out[x][c] = srgb[static_cast<std::size_t>(clamped * 8192.f + 0.5f)];
            }
        }
    }
    return bgr;
}

namespace {
void check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) throw std::runtime_error(std::string(operation) + " HRESULT=" + std::to_string(static_cast<unsigned>(hr)));
}

float sdrWhiteScale(const WCHAR* deviceName) {
    UINT32 n = 0, m = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &n, &m) == ERROR_SUCCESS) {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(n);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(m);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &n, paths.data(), &m, modes.data(), nullptr) == ERROR_SUCCESS) {
            for (UINT32 i = 0; i < n; ++i) {
                const auto& p = paths[i];
                DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
                source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), p.sourceInfo.adapterId, p.sourceInfo.id};
                if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || _wcsicmp(source.viewGdiDeviceName, deviceName)) continue;
                DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
                white.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, sizeof(white), p.targetInfo.adapterId, p.targetInfo.id};
                if (DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS && white.SDRWhiteLevel > 0)
                    return white.SDRWhiteLevel / 1000.f;
            }
        }
    }
    return 1.0f;
}

struct Desktop {
    std::mutex mutex;
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIOutput6> output;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIOutputDuplication> duplication;
    ComPtr<ID3D11Texture2D> staging;
    DXGI_OUTPUT_DESC1 desc{};
    HMONITOR monitor = nullptr;
    bool hdr = false;
    float white = 1;
    std::chrono::steady_clock::time_point refresh{};
    Rect previous{};
    cv::Mat last;
    std::size_t yield_count = 0;

    void releaseDuplicationLocked() noexcept {
        duplication.Reset();
        staging.Reset();
        last.release();
        previous = {};
    }

    void reset() {
        releaseDuplicationLocked();
        context.Reset(); device.Reset(); output.Reset(); factory.Reset();
        monitor = nullptr;
    }

    void select(HMONITOR target) {
        if (monitor != target || !factory || !factory->IsCurrent()) {
            reset();
            check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
            for (UINT a = 0; !output; ++a) {
                ComPtr<IDXGIAdapter1> adapter;
                const auto hr = factory->EnumAdapters1(a, &adapter);
                if (hr == DXGI_ERROR_NOT_FOUND) throw std::runtime_error("Capture display unavailable");
                check(hr, "EnumAdapters1");
                for (UINT o = 0; ; ++o) {
                    ComPtr<IDXGIOutput> item;
                    const auto result = adapter->EnumOutputs(o, &item);
                    if (result == DXGI_ERROR_NOT_FOUND) break;
                    check(result, "EnumOutputs");
                    DXGI_OUTPUT_DESC basic{};
                    check(item->GetDesc(&basic), "GetDesc");
                    if (basic.Monitor != target) continue;
                    check(item.As(&output), "IDXGIOutput6");
                    break;
                }
            }
            monitor = target; refresh = {};
        }
        const auto now = std::chrono::steady_clock::now();
        if (now < refresh) return;
        check(output->GetDesc1(&desc), "GetDesc1");
        hdr = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
        if (hdr) white = sdrWhiteScale(desc.DeviceName);
        else { duplication.Reset(); staging.Reset(); last.release(); }
        refresh = now + std::chrono::seconds(1);
    }

    cv::Mat grab(const Rect& rect, const ScreenCapture& sdrFallback) {
        if (!duplication) {
            ComPtr<IDXGIAdapter> adapter;
            check(output->GetParent(IID_PPV_ARGS(&adapter)), "GetParent");
            if (!device) check(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "D3D11CreateDevice");
            const DXGI_FORMAT format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            const HRESULT dupHr = output->DuplicateOutput1(device.Get(), 0, 1, &format, &duplication);
            if (dupHr == E_INVALIDARG || dupHr == DXGI_ERROR_INVALID_CALL || dupHr == E_ACCESSDENIED ||
                dupHr == DXGI_ERROR_UNSUPPORTED) {
                // Another consumer in this process (such as AI Aim DxgiFrameSource) already holds
                // the single per-output DXGI duplication session, or session is momentarily locked.
                return sdrFallback.grabBgr(rect);
            }
            check(dupHr, "DuplicateOutput1");
        }
        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> resource;
        const auto result = duplication->AcquireNextFrame(last.empty() || previous != rect ? 120 : 5, &info, &resource);
        if (result == DXGI_ERROR_WAIT_TIMEOUT) {
            if (!last.empty() && previous == rect) return last.clone();
            return sdrFallback.grabBgr(rect);
        }
        if (result == DXGI_ERROR_ACCESS_LOST || result == DXGI_ERROR_INVALID_CALL) {
            duplication.Reset();
            staging.Reset();
            return sdrFallback.grabBgr(rect);
        }
        check(result, "AcquireNextFrame");
        ScopeExit release([&] { duplication->ReleaseFrame(); });
        if (!resource || (info.LastPresentTime.QuadPart == 0 && !last.empty() && previous == rect)) {
            if (!last.empty() && previous == rect) return last.clone();
            return sdrFallback.grabBgr(rect);
        }
        ComPtr<ID3D11Texture2D> texture;
        check(resource.As(&texture), "Desktop texture");
        D3D11_TEXTURE2D_DESC t{}; texture->GetDesc(&t);
        if (t.Format != DXGI_FORMAT_R16G16B16A16_FLOAT) throw std::runtime_error("HDR desktop did not supply FP16 pixels");
        int x = rect.left - desc.DesktopCoordinates.left, y = rect.top - desc.DesktopCoordinates.top;
        int w = rect.width, h = rect.height, rotate = -1;
        switch (desc.Rotation) {
        case DXGI_MODE_ROTATION_ROTATE90:
            { const int oldX = x; x = y; y = int(t.Height) - oldX - w; std::swap(w,h); rotate = cv::ROTATE_90_CLOCKWISE; } break;
        case DXGI_MODE_ROTATION_ROTATE180:
            x = int(t.Width)-x-w; y = int(t.Height)-y-h; rotate = cv::ROTATE_180; break;
        case DXGI_MODE_ROTATION_ROTATE270:
            { const int oldY = y; y = x; x = int(t.Width) - oldY - h; std::swap(w,h); rotate = cv::ROTATE_90_COUNTERCLOCKWISE; } break;
        default: break;
        }
        if (x<0 || y<0 || x+w>int(t.Width) || y+h>int(t.Height)) return {};
        D3D11_TEXTURE2D_DESC s{};
        if (staging) staging->GetDesc(&s);
        if (s.Width != UINT(w) || s.Height != UINT(h)) {
            s = {}; s.Width=w; s.Height=h; s.MipLevels=1; s.ArraySize=1; s.SampleDesc.Count=1;
            s.Format=t.Format; s.Usage=D3D11_USAGE_STAGING; s.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            check(device->CreateTexture2D(&s, nullptr, staging.ReleaseAndGetAddressOf()), "Create staging texture");
        }
        D3D11_BOX box{UINT(x),UINT(y),0,UINT(x+w),UINT(y+h),1};
        context->CopySubresourceRegion(staging.Get(),0,0,0,0,texture.Get(),0,&box);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped), "Map HDR region");
        ScopeExit unmap([&] { context->Unmap(staging.Get(),0); });
        last = iconSrgbFromScRgb(cv::Mat(h,w,CV_16FC4,mapped.pData,mapped.RowPitch), white);
        if (rotate >= 0) cv::rotate(last, last, rotate);
        previous = rect;
        return last.clone();
    }
};

// Windows allows one duplication session per output per process.
std::shared_ptr<Desktop> sharedDesktop() {
    static std::weak_ptr<Desktop> current;
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    auto desktop = current.lock();
    if (!desktop) { desktop = std::make_shared<Desktop>(); current = desktop; }
    return desktop;
}

class IconCapture final : public IFrameCapture {
    ScreenCapture sdr_;
    std::shared_ptr<Desktop> desktop_ = sharedDesktop();
public:
    cv::Mat grabBgr(const Rect& rect) const override {
        if (!rect.valid()) return {};
        const std::int64_t right = static_cast<std::int64_t>(rect.left) + rect.width;
        const std::int64_t bottom = static_cast<std::int64_t>(rect.top) + rect.height;
        if (right > INT_MAX || bottom > INT_MAX) return {};
        RECT bounds{rect.left, rect.top, static_cast<LONG>(right), static_cast<LONG>(bottom)};
        auto target = MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL);
        if (!target) return {};
        {
            std::lock_guard lock(desktop_->mutex);
            if (desktop_->yield_count == 0) {
                try {
                    desktop_->select(target);
                    if (desktop_->hdr) {
                        return desktop_->grab(rect, sdr_);
                    }
                } catch (...) { desktop_->reset(); throw; }
            }
        }
        return sdr_.grabBgr(rect);
    }
};
}
std::unique_ptr<IFrameCapture> makeIconScreenCapture() { return std::make_unique<IconCapture>(); }

std::shared_ptr<void> acquireExclusiveDxgiOutputSession() {
    auto desktop = sharedDesktop();
    {
        std::lock_guard lock(desktop->mutex);
        ++desktop->yield_count;
        desktop->releaseDuplicationLocked();
    }
    return std::shared_ptr<void>(nullptr, [desktop = std::move(desktop)](void*) noexcept {
        std::lock_guard lock(desktop->mutex);
        if (desktop->yield_count > 0) {
            --desktop->yield_count;
        }
    });
}

bool isDxgiOutputSessionYielded() noexcept {
    auto desktop = sharedDesktop();
    std::lock_guard lock(desktop->mutex);
    return desktop->yield_count > 0;
}
} // namespace pubg

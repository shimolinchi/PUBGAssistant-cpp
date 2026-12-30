#include "pubg_ai_aim/WindowsAdapters.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <stdexcept>
#include <utility>
#include <vector>

namespace pubg::ai_aim {
namespace {

using Microsoft::WRL::ComPtr;

float fp16ToFloat(std::uint16_t h) noexcept {
    const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000u) << 16;
    const std::uint32_t exp = (h >> 10) & 0x1Fu;
    const std::uint32_t mant = h & 0x03FFu;
    std::uint32_t bits = 0;
    if (exp == 0) {
        if (mant != 0) {
            std::uint32_t m = mant;
            std::uint32_t e = 127 - 14;
            while ((m & 0x0400u) == 0) {
                m <<= 1;
                --e;
            }
            bits = sign | (e << 23) | ((m & 0x03FFu) << 13);
        } else {
            bits = sign;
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

const std::vector<float>& fp16FloatLut() {
    static const auto lut = [] {
        std::vector<float> table(65536);
        for (std::size_t i = 0; i < table.size(); ++i) {
            table[i] = fp16ToFloat(static_cast<std::uint16_t>(i));
        }
        return table;
    }();
    return lut;
}

float querySdrWhiteScale(const WCHAR* device_name) noexcept {
    if (!device_name || device_name[0] == L'\0') {
        return 1.0f;
    }
    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS ||
        path_count == 0) {
        return 1.0f;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
    if (QueryDisplayConfig(
            QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) !=
        ERROR_SUCCESS) {
        return 1.0f;
    }
    for (UINT32 i = 0; i < path_count; ++i) {
        const auto& path = paths[i];
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {
            DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
            sizeof(source),
            path.sourceInfo.adapterId,
            path.sourceInfo.id,
        };
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
            _wcsicmp(source.viewGdiDeviceName, device_name) != 0) {
            continue;
        }
        DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
        white.header = {
            DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL,
            sizeof(white),
            path.targetInfo.adapterId,
            path.targetInfo.id,
        };
        if (DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS && white.SDRWhiteLevel > 0) {
            return static_cast<float>(white.SDRWhiteLevel) / 1000.0f;
        }
    }
    return 1.0f;
}

const std::array<std::uint8_t, 1024>& unorm10Lut() noexcept {
    static const auto lut = [] {
        std::array<std::uint8_t, 1024> table{};
        for (std::uint32_t i = 0; i < table.size(); ++i) {
            table[i] = static_cast<std::uint8_t>((i * 255u + 511u) / 1023u);
        }
        return table;
    }();
    return lut;
}

const std::array<std::uint8_t, 4097>& srgbLut() noexcept {
    static const auto lut = [] {
        std::array<std::uint8_t, 4097> table{};
        for (std::size_t i = 0; i < table.size(); ++i) {
            const double x = static_cast<double>(i) / static_cast<double>(table.size() - 1);
            const double s = x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1.0 / 2.4) - 0.055;
            table[i] = static_cast<std::uint8_t>(std::clamp(std::lround(s * 255.0), 0L, 255L));
        }
        return table;
    }();
    return lut;
}

class FrameReleaseGuard {
public:
    explicit FrameReleaseGuard(ComPtr<IDXGIOutputDuplication> duplication) noexcept
        : duplication_(std::move(duplication)) {}
    ~FrameReleaseGuard() {
        if (duplication_) {
            duplication_->ReleaseFrame();
        }
    }
    FrameReleaseGuard(const FrameReleaseGuard&) = delete;
    FrameReleaseGuard& operator=(const FrameReleaseGuard&) = delete;

private:
    ComPtr<IDXGIOutputDuplication> duplication_;
};

class MapGuard {
public:
    MapGuard(ID3D11DeviceContext* context, ID3D11Texture2D* texture) noexcept
        : context_(context), texture_(texture) {}
    ~MapGuard() {
        if (context_ && texture_) {
            context_->Unmap(texture_, 0);
        }
    }
    MapGuard(const MapGuard&) = delete;
    MapGuard& operator=(const MapGuard&) = delete;

private:
    ID3D11DeviceContext* context_;
    ID3D11Texture2D* texture_;
};

class DxgiFrameSource final : public IFrameSource {
public:
    explicit DxgiFrameSource(DxgiFrameSourceConfig config) : config_(config) {
        config_.roi_width = std::max(config_.roi_width, 1);
        config_.roi_height = std::max(config_.roi_height, 1);
        initialize();
    }

    CaptureStatus capture(Frame& frame, std::stop_token stop) override {
        if (stop.stop_requested()) {
            return CaptureStatus::Stopped;
        }
        if (!duplication_ && !initialize()) {
            return CaptureStatus::RecoverableError;
        }

        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> resource;
        const HRESULT acquire = duplication_->AcquireNextFrame(0, &info, &resource);
        if (acquire == DXGI_ERROR_WAIT_TIMEOUT) {
            return CaptureStatus::NoFrame;
        }
        if (acquire == DXGI_ERROR_ACCESS_LOST) {
            resetDevice();
            initialize();
            return CaptureStatus::RecoverableError;
        }
        if (FAILED(acquire)) {
            resetDevice();
            return CaptureStatus::RecoverableError;
        }
        const Clock::time_point acquired_at = Clock::now();
        // Keep the acquired duplication alive until ReleaseFrame, even when an
        // error path resets the source's device members below.
        FrameReleaseGuard release_frame(duplication_);
        if (info.LastPresentTime.QuadPart == 0 && sequence_ > 0) {
            return CaptureStatus::NoFrame;
        }
        if (!resource) {
            return CaptureStatus::NoFrame;
        }

        ComPtr<ID3D11Texture2D> desktop_texture;
        const HRESULT texture_result = resource.As(&desktop_texture);
        resource.Reset();
        if (FAILED(texture_result)) {
            return CaptureStatus::RecoverableError;
        }

        D3D11_TEXTURE2D_DESC desktop_desc{};
        desktop_texture->GetDesc(&desktop_desc);
        if (desktop_desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
            desktop_desc.Format != DXGI_FORMAT_B8G8R8X8_UNORM &&
            desktop_desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM &&
            desktop_desc.Format != DXGI_FORMAT_R10G10B10A2_UNORM &&
            desktop_desc.Format != DXGI_FORMAT_R16G16B16A16_FLOAT) {
            return CaptureStatus::RecoverableError;
        }
        if (!ensureStaging(desktop_desc)) {
            return CaptureStatus::RecoverableError;
        }

        D3D11_BOX source_box{};
        source_box.left = static_cast<UINT>(roi_left_);
        source_box.top = static_cast<UINT>(roi_top_);
        source_box.right = static_cast<UINT>(roi_left_ + roi_width_);
        source_box.bottom = static_cast<UINT>(roi_top_ + roi_height_);
        source_box.front = 0;
        source_box.back = 1;
        context_->CopySubresourceRegion(staging_.Get(), 0, 0, 0, 0, desktop_texture.Get(), 0, &source_box);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT map_result = context_->Map(
            staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(map_result)) {
            resetDevice();
            return CaptureStatus::RecoverableError;
        }
        MapGuard unmap(context_.Get(), staging_.Get());

        frame.sequence = ++sequence_;
        frame.timestamp = acquired_at;
        frame.width = roi_width_;
        frame.height = roi_height_;
        frame.stride = roi_width_ * 4;
        frame.format = PixelFormat::Bgra8;
        frame.desktop_left = output_desc_.DesktopCoordinates.left + roi_left_;
        frame.desktop_top = output_desc_.DesktopCoordinates.top + roi_top_;
        frame.screen_width = static_cast<int>(desktop_desc.Width);
        frame.screen_height = static_cast<int>(desktop_desc.Height);
        frame.screen_center_x = output_desc_.DesktopCoordinates.left +
            static_cast<int>(desktop_desc.Width / 2);
        frame.screen_center_y = output_desc_.DesktopCoordinates.top +
            static_cast<int>(desktop_desc.Height / 2);
        frame.pixels.resize(static_cast<std::size_t>(frame.stride) * frame.height);

        const auto* source = static_cast<const std::uint8_t*>(mapped.pData);
        auto* dst_base = reinterpret_cast<std::uint8_t*>(frame.pixels.data());
        if (desktop_desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
            desktop_desc.Format == DXGI_FORMAT_B8G8R8X8_UNORM) {
            if (mapped.RowPitch == static_cast<UINT>(frame.stride)) {
                std::memcpy(
                    dst_base,
                    source,
                    static_cast<std::size_t>(frame.stride) * static_cast<std::size_t>(frame.height));
            } else {
                for (int row = 0; row < frame.height; ++row) {
                    std::memcpy(
                        dst_base + static_cast<std::size_t>(row) * frame.stride,
                        source + static_cast<std::size_t>(row) * mapped.RowPitch,
                        static_cast<std::size_t>(frame.stride));
                }
            }
        } else if (desktop_desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM) {
            for (int row = 0; row < frame.height; ++row) {
                const auto* src_row = source + static_cast<std::size_t>(row) * mapped.RowPitch;
                auto* dst_row = dst_base + static_cast<std::size_t>(row) * frame.stride;
                for (int col = 0; col < frame.width; ++col) {
                    dst_row[col * 4 + 0] = src_row[col * 4 + 2];
                    dst_row[col * 4 + 1] = src_row[col * 4 + 1];
                    dst_row[col * 4 + 2] = src_row[col * 4 + 0];
                    dst_row[col * 4 + 3] = src_row[col * 4 + 3];
                }
            }
        } else if (desktop_desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
            const auto& lut10 = unorm10Lut();
            for (int row = 0; row < frame.height; ++row) {
                const auto* src_row = reinterpret_cast<const std::uint32_t*>(
                    source + static_cast<std::size_t>(row) * mapped.RowPitch);
                auto* dst_row = dst_base + static_cast<std::size_t>(row) * frame.stride;
                for (int col = 0; col < frame.width; ++col) {
                    const std::uint32_t packed = src_row[col];
                    dst_row[col * 4 + 0] = lut10[(packed >> 20) & 0x3FFu];
                    dst_row[col * 4 + 1] = lut10[(packed >> 10) & 0x3FFu];
                    dst_row[col * 4 + 2] = lut10[packed & 0x3FFu];
                    dst_row[col * 4 + 3] = 255u;
                }
            }
        } else if (desktop_desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
            if (acquired_at >= next_white_refresh_) {
                sdr_white_scale_ = std::max(0.1f, querySdrWhiteScale(output_desc_.DeviceName));
                next_white_refresh_ = acquired_at + std::chrono::seconds(2);
            }
            const float inv_white = 1.0f / sdr_white_scale_;
            const float* fp16_lut = fp16FloatLut().data();
            const auto& lut = srgbLut();
            if (sdr_white_scale_ != cached_lut_white_scale_) {
                std::uint16_t knee = 0;
                for (std::uint32_t h = 0; h < direct_srgb_lut_.size(); ++h) {
                    const float v = fp16_lut[h] * inv_white;
                    if (v <= 0.9f) {
                        knee = static_cast<std::uint16_t>(h);
                    }
                    const float clamped = std::clamp(v, 0.0f, 1.0f);
                    direct_srgb_lut_[h] = lut[static_cast<std::size_t>(clamped * 4096.0f + 0.5f)];
                }
                hdr_knee_fp16_ = knee;
                cached_lut_white_scale_ = sdr_white_scale_;
            }
            const std::uint16_t knee = hdr_knee_fp16_;
            const std::uint8_t* direct_lut = direct_srgb_lut_.data();
            for (int row = 0; row < frame.height; ++row) {
                const auto* src_row = reinterpret_cast<const std::uint16_t*>(
                    source + static_cast<std::size_t>(row) * mapped.RowPitch);
                auto* dst_row = dst_base + static_cast<std::size_t>(row) * frame.stride;
                for (int col = 0; col < frame.width; ++col) {
                    const std::uint16_t hr = src_row[col * 4 + 0];
                    const std::uint16_t hg = src_row[col * 4 + 1];
                    const std::uint16_t hb = src_row[col * 4 + 2];
                    if (hr <= knee && hg <= knee && hb <= knee) {
                        dst_row[col * 4 + 0] = direct_lut[hb];
                        dst_row[col * 4 + 1] = direct_lut[hg];
                        dst_row[col * 4 + 2] = direct_lut[hr];
                        dst_row[col * 4 + 3] = 255u;
                        continue;
                    }
                    const float r = fp16_lut[hr] * inv_white;
                    const float g = fp16_lut[hg] * inv_white;
                    const float b = fp16_lut[hb] * inv_white;
                    const float peak = std::max({r, g, b});
                    const float gain = peak > 0.9f ? (1.0f - 0.01f / (peak - 0.8f)) / peak : 1.0f;
                    const auto toSrgb = [&](float v) noexcept -> std::uint8_t {
                        const float scaled = v * gain;
                        const float clamped = std::isfinite(scaled) ? std::clamp(scaled, 0.0f, 1.0f) : 0.0f;
                        return lut[static_cast<std::size_t>(clamped * 4096.0f + 0.5f)];
                    };
                    dst_row[col * 4 + 0] = toSrgb(b);
                    dst_row[col * 4 + 1] = toSrgb(g);
                    dst_row[col * 4 + 2] = toSrgb(r);
                    dst_row[col * 4 + 3] = 255u;
                }
            }
        }
        return CaptureStatus::FrameReady;
    }

private:
    bool initialize() {
        resetDevice();

        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            return false;
        }
        if (!selectOutput(factory.Get())) {
            return false;
        }
        if (output_desc_.Rotation != DXGI_MODE_ROTATION_IDENTITY &&
            output_desc_.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED) {
            return false;
        }

        D3D_FEATURE_LEVEL feature_level{};
        constexpr D3D_FEATURE_LEVEL levels[]{
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0,
        };
        const HRESULT create = D3D11CreateDevice(
            adapter_.Get(),
            D3D_DRIVER_TYPE_UNKNOWN,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels,
            static_cast<UINT>(std::size(levels)),
            D3D11_SDK_VERSION,
            &device_,
            &feature_level,
            &context_);
        if (FAILED(create)) {
            return false;
        }

        ComPtr<IDXGIDevice1> dxgi_device;
        if (SUCCEEDED(device_.As(&dxgi_device))) {
            dxgi_device->SetMaximumFrameLatency(1);
        }

        ComPtr<IDXGIOutput1> output1;
        if (FAILED(output_.As(&output1))) {
            return false;
        }
        return SUCCEEDED(output1->DuplicateOutput(device_.Get(), &duplication_));
    }

    bool selectOutput(IDXGIFactory1* factory) {
        if (!factory) {
            return false;
        }
        if (config_.preferred_output.has_value() &&
            trySelectPreferredOutput(factory, *config_.preferred_output)) {
            return true;
        }
        if (FAILED(factory->EnumAdapters1(config_.adapter_index, &adapter_))) {
            return false;
        }
        if (FAILED(adapter_->EnumOutputs(config_.output_index, &output_))) {
            return false;
        }
        return SUCCEEDED(output_->GetDesc(&output_desc_));
    }

    bool trySelectPreferredOutput(IDXGIFactory1* factory, const DesktopRect& preferred) {
        if (preferred.width <= 0 || preferred.height <= 0) {
            return false;
        }

        const std::int64_t preferred_right =
            static_cast<std::int64_t>(preferred.left) + preferred.width;
        const std::int64_t preferred_bottom =
            static_cast<std::int64_t>(preferred.top) + preferred.height;
        const std::int64_t center_x =
            static_cast<std::int64_t>(preferred.left) + preferred.width / 2;
        const std::int64_t center_y =
            static_cast<std::int64_t>(preferred.top) + preferred.height / 2;

        ComPtr<IDXGIAdapter1> center_adapter;
        ComPtr<IDXGIOutput> center_output;
        DXGI_OUTPUT_DESC center_desc{};
        for (UINT adapter_index = 0;; ++adapter_index) {
            ComPtr<IDXGIAdapter1> adapter;
            const HRESULT adapter_result = factory->EnumAdapters1(adapter_index, &adapter);
            if (adapter_result == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (FAILED(adapter_result)) {
                continue;
            }
            for (UINT output_index = 0;; ++output_index) {
                ComPtr<IDXGIOutput> output;
                const HRESULT output_result = adapter->EnumOutputs(output_index, &output);
                if (output_result == DXGI_ERROR_NOT_FOUND) {
                    break;
                }
                if (FAILED(output_result)) {
                    continue;
                }
                DXGI_OUTPUT_DESC desc{};
                if (FAILED(output->GetDesc(&desc))) {
                    continue;
                }
                const RECT& rect = desc.DesktopCoordinates;
                const bool exact =
                    rect.left == preferred.left && rect.top == preferred.top &&
                    static_cast<std::int64_t>(rect.right) == preferred_right &&
                    static_cast<std::int64_t>(rect.bottom) == preferred_bottom;
                if (exact) {
                    adapter_ = std::move(adapter);
                    output_ = std::move(output);
                    output_desc_ = desc;
                    return true;
                }
                const bool contains_center =
                    center_x >= rect.left && center_x < rect.right &&
                    center_y >= rect.top && center_y < rect.bottom;
                if (contains_center && !center_output) {
                    center_adapter = adapter;
                    center_output = output;
                    center_desc = desc;
                }
            }
        }
        if (!center_output) {
            return false;
        }
        adapter_ = std::move(center_adapter);
        output_ = std::move(center_output);
        output_desc_ = center_desc;
        return true;
    }

    bool ensureStaging(const D3D11_TEXTURE2D_DESC& desktop_desc) {
        const int width = static_cast<int>(desktop_desc.Width);
        const int height = static_cast<int>(desktop_desc.Height);
        const int wanted_width = std::min(config_.roi_width, width);
        const int wanted_height = std::min(config_.roi_height, height);
        const int wanted_left = std::max((width - wanted_width) / 2, 0);
        const int wanted_top = std::max((height - wanted_height) / 2, 0);
        if (staging_ && wanted_width == roi_width_ && wanted_height == roi_height_ &&
            wanted_left == roi_left_ && wanted_top == roi_top_ &&
            desktop_desc.Format == staging_format_) {
            return true;
        }

        staging_.Reset();
        D3D11_TEXTURE2D_DESC staging_desc{};
        staging_desc.Width = static_cast<UINT>(wanted_width);
        staging_desc.Height = static_cast<UINT>(wanted_height);
        staging_desc.MipLevels = 1;
        staging_desc.ArraySize = 1;
        staging_desc.Format = desktop_desc.Format;
        staging_desc.SampleDesc.Count = 1;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device_->CreateTexture2D(&staging_desc, nullptr, &staging_))) {
            return false;
        }
        roi_width_ = wanted_width;
        roi_height_ = wanted_height;
        roi_left_ = wanted_left;
        roi_top_ = wanted_top;
        staging_format_ = desktop_desc.Format;
        return true;
    }

    void resetDevice() noexcept {
        staging_.Reset();
        duplication_.Reset();
        context_.Reset();
        device_.Reset();
        output_.Reset();
        adapter_.Reset();
        roi_width_ = 0;
        roi_height_ = 0;
        roi_left_ = 0;
        roi_top_ = 0;
        staging_format_ = DXGI_FORMAT_UNKNOWN;
        sdr_white_scale_ = 1.0f;
        next_white_refresh_ = {};
    }

    DxgiFrameSourceConfig config_;
    DXGI_OUTPUT_DESC output_desc_{};
    ComPtr<IDXGIAdapter1> adapter_;
    ComPtr<IDXGIOutput> output_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutputDuplication> duplication_;
    ComPtr<ID3D11Texture2D> staging_;
    int roi_width_ = 0;
    int roi_height_ = 0;
    int roi_left_ = 0;
    int roi_top_ = 0;
    DXGI_FORMAT staging_format_ = DXGI_FORMAT_UNKNOWN;
    float sdr_white_scale_ = 1.0f;
    float cached_lut_white_scale_ = -1.0f;
    std::uint16_t hdr_knee_fp16_ = 0;
    std::array<std::uint8_t, 0x7C00> direct_srgb_lut_{};
    Clock::time_point next_white_refresh_{};
    std::uint64_t sequence_ = 0;
};

} // namespace

std::unique_ptr<IFrameSource> makeDxgiFrameSource(const DxgiFrameSourceConfig& config) {
    return std::make_unique<DxgiFrameSource>(config);
}

} // namespace pubg::ai_aim

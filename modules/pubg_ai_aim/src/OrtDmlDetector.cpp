#include "pubg_ai_aim/WindowsAdapters.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
#include <onnxruntime_c_api.h>

#include "pubg_ai_aim/Algorithms.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#if defined(_M_X64)
#include <immintrin.h>
#include <intrin.h>
#endif
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace pubg::ai_aim {
namespace {

using AppendDmlFn = OrtStatus*(ORT_API_CALL*)(OrtSessionOptions*, int);

std::runtime_error windowsError(const char* operation) {
    return std::runtime_error(
        std::string(operation) + " failed with Win32 error " + std::to_string(GetLastError()));
}

#if defined(_M_X64)
bool cpuSupportsAvx2() noexcept {
    int info[4]{};
    __cpuid(info, 0);
    if (info[0] < 7) {
        return false;
    }
    __cpuid(info, 1);
    const bool osxsave = (info[2] & (1 << 27)) != 0;
    const bool avx = (info[2] & (1 << 28)) != 0;
    if (!osxsave || !avx) {
        return false;
    }
    if ((_xgetbv(0) & 0x6u) != 0x6u) {
        return false;
    }
    __cpuidex(info, 7, 0);
    return (info[1] & (1 << 5)) != 0;
}

bool hasAvx2() noexcept {
    static const bool supported = cpuSupportsAvx2();
    return supported;
}
#endif

class OrtDmlDetector final : public IObjectDetector {
public:
    explicit OrtDmlDetector(OrtDmlDetectorConfig config) : config_(std::move(config)) {
        applyDecoderConfig(config_.decoder, config_.compatibility);
        try {
            loadRuntime();
            initializeSession();
        } catch (...) {
            cleanup();
            throw;
        }
    }

    ~OrtDmlDetector() override { cleanup(); }

    bool updateDecoderConfig(
        const DetectorConfig& config,
        CompatibilityMode compatibility) override {
        applyDecoderConfig(config, compatibility);
        return true;
    }

    std::string_view backendName() const noexcept override {
        return dml_enabled_ ? "DirectML" : "CPU";
    }

    std::vector<Detection> infer(const Frame& frame, std::stop_token stop) override {
        if (stop.stop_requested()) {
            throw std::runtime_error("ONNX inference cancelled before Run");
        }
        preprocess(frame);
        OrtValue* input = ensureInputTensorValue();

        const char* input_names[]{config_.input_name.c_str()};
        const char* output_names[]{config_.output_name.c_str()};
        OrtValue* output = nullptr;
        check(api_->Run(
            session_,
            nullptr,
            input_names,
            &input,
            1,
            output_names,
            1,
            &output));
        ValueGuard output_guard(api_, output);

        int is_tensor = 0;
        check(api_->IsTensor(output, &is_tensor));
        if (is_tensor == 0) {
            throw std::runtime_error("ONNX output0 is not a tensor");
        }

        OrtTensorTypeAndShapeInfo* shape = nullptr;
        check(api_->GetTensorTypeAndShape(output, &shape));
        ShapeGuard shape_guard(api_, shape);
        ONNXTensorElementDataType element_type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        check(api_->GetTensorElementType(shape, &element_type));
        if (element_type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            throw std::runtime_error("ONNX output0 must use FLOAT elements");
        }

        std::size_t rank = 0;
        check(api_->GetDimensionsCount(shape, &rank));
        if (rank != 3) {
            throw std::runtime_error("ONNX output0 must have rank 3 with layout [1,C,N]");
        }
        std::array<std::int64_t, 3> output_dimensions{};
        check(api_->GetDimensions(
            shape, output_dimensions.data(), output_dimensions.size()));
        const std::int64_t expected_channels =
            static_cast<std::int64_t>(config_.decoder.class_count) + 4;
        const std::array<std::int64_t, 3> expected_dimensions{
            1,
            expected_channels,
            static_cast<std::int64_t>(config_.decoder.anchor_count),
        };
        if (output_dimensions != expected_dimensions) {
            throw std::runtime_error("ONNX output0 layout does not match configured [1,C,N]");
        }

        const std::size_t required =
            static_cast<std::size_t>(expected_channels) *
            static_cast<std::size_t>(config_.decoder.anchor_count);

        float* output_data = nullptr;
        check(api_->GetTensorMutableData(output, reinterpret_cast<void**>(&output_data)));
        std::vector<Detection> detections = decodeYoloV8(
            std::span<const float>(output_data, required),
            config_.decoder,
            config_.compatibility);
        if (frame.width != config_.decoder.input_width ||
            frame.height != config_.decoder.input_height) {
            const float scale_x = static_cast<float>(frame.width) /
                static_cast<float>(config_.decoder.input_width);
            const float scale_y = static_cast<float>(frame.height) /
                static_cast<float>(config_.decoder.input_height);
            scaleDetectionBoxes(detections, scale_x, scale_y);
        }
        return detections;
    }

private:
    void applyDecoderConfig(
        const DetectorConfig& decoder,
        CompatibilityMode compatibility) {
        AimConfig sanitized;
        sanitized.detector = decoder;
        sanitized.compatibility = compatibility;
        sanitized.sanitize();
        config_.decoder = sanitized.detector;
        config_.compatibility = sanitized.compatibility;
    }

    class ValueGuard {
    public:
        ValueGuard(const OrtApi* api, OrtValue* value) noexcept : api_(api), value_(value) {}
        ~ValueGuard() { if (value_) api_->ReleaseValue(value_); }
        ValueGuard(const ValueGuard&) = delete;
        ValueGuard& operator=(const ValueGuard&) = delete;
    private:
        const OrtApi* api_;
        OrtValue* value_;
    };

    class ShapeGuard {
    public:
        ShapeGuard(const OrtApi* api, OrtTensorTypeAndShapeInfo* value) noexcept
            : api_(api), value_(value) {}
        ~ShapeGuard() { if (value_) api_->ReleaseTensorTypeAndShapeInfo(value_); }
        ShapeGuard(const ShapeGuard&) = delete;
        ShapeGuard& operator=(const ShapeGuard&) = delete;
    private:
        const OrtApi* api_;
        OrtTensorTypeAndShapeInfo* value_;
    };

    void loadRuntime() {
        const std::filesystem::path absolute = std::filesystem::absolute(config_.runtime_library);
        runtime_ = LoadLibraryExW(
            absolute.c_str(),
            nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!runtime_) {
            throw windowsError("LoadLibraryExW(onnxruntime.dll)");
        }
        const auto get_api_base = reinterpret_cast<decltype(&OrtGetApiBase)>(
            GetProcAddress(runtime_, "OrtGetApiBase"));
        if (!get_api_base) {
            throw std::runtime_error("onnxruntime.dll does not export OrtGetApiBase");
        }
        const OrtApiBase* api_base = get_api_base();
        if (!api_base) {
            throw std::runtime_error("OrtGetApiBase returned null");
        }
        api_ = api_base->GetApi(ORT_API_VERSION);
        if (!api_) {
            throw std::runtime_error("onnxruntime.dll rejected ORT API version 15");
        }
        append_dml_ = reinterpret_cast<AppendDmlFn>(
            GetProcAddress(runtime_, "OrtSessionOptionsAppendExecutionProvider_DML"));
    }

    void initializeSession() {
        check(api_->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "pubg_ai_aim", &env_));
        const std::filesystem::path model = std::filesystem::absolute(config_.model_path);
        configureSessionOptions(config_.prefer_directml);
        OrtStatus* create_status =
            api_->CreateSession(env_, model.c_str(), session_options_, &session_);
        if (create_status && dml_enabled_ && config_.allow_cpu_fallback) {
            api_->ReleaseStatus(create_status);
            if (session_) {
                api_->ReleaseSession(session_);
                session_ = nullptr;
            }
            configureSessionOptions(false);
            check(api_->CreateSession(env_, model.c_str(), session_options_, &session_));
        } else {
            check(create_status);
        }
        check(api_->CreateCpuMemoryInfo(
            OrtArenaAllocator, OrtMemTypeDefault, &memory_info_));
    }

    void createBaseSessionOptions(bool for_dml) {
        check(api_->CreateSessionOptions(&session_options_));
        check(api_->SetSessionGraphOptimizationLevel(session_options_, ORT_ENABLE_ALL));
        if (for_dml) {
            check(api_->DisableMemPattern(session_options_));
            check(api_->SetSessionExecutionMode(session_options_, ORT_SEQUENTIAL));
        } else {
            check(api_->EnableMemPattern(session_options_));
        }
    }

    void configureSessionOptions(bool request_dml) {
        if (session_options_) {
            api_->ReleaseSessionOptions(session_options_);
            session_options_ = nullptr;
        }
        dml_enabled_ = false;
        createBaseSessionOptions(request_dml);
        if (!request_dml) {
            return;
        }
        if (!append_dml_) {
            if (!config_.allow_cpu_fallback) {
                throw std::runtime_error("ONNX Runtime does not export the DirectML provider");
            }
            api_->ReleaseSessionOptions(session_options_);
            session_options_ = nullptr;
            createBaseSessionOptions(false);
            return;
        }
        if (OrtStatus* status = append_dml_(session_options_, config_.dml_device_index)) {
            const char* message = api_->GetErrorMessage(status);
            const std::string copy = message ? message : "DirectML provider initialization failed";
            api_->ReleaseStatus(status);
            if (!config_.allow_cpu_fallback) {
                throw std::runtime_error(copy);
            }
            api_->ReleaseSessionOptions(session_options_);
            session_options_ = nullptr;
            createBaseSessionOptions(false);
            return;
        }
        dml_enabled_ = true;
    }

    void check(OrtStatus* status) const {
        if (!status) {
            return;
        }
        const char* message = api_->GetErrorMessage(status);
        std::string copy = message ? message : "unknown ONNX Runtime error";
        api_->ReleaseStatus(status);
        throw std::runtime_error(copy);
    }

    void preprocess(const Frame& frame) {
        if (frame.width <= 0 || frame.height <= 0 || frame.stride <= 0 || frame.pixels.empty()) {
            throw std::invalid_argument("frame is empty");
        }
        int channels = 0;
        switch (frame.format) {
        case PixelFormat::Bgra8:
            channels = 4;
            break;
        case PixelFormat::Bgr8:
        case PixelFormat::Rgb8:
            channels = 3;
            break;
        default:
            throw std::invalid_argument("unsupported pixel format");
        }
        if (frame.stride < frame.width * channels ||
            frame.pixels.size() < static_cast<std::size_t>(frame.stride) * frame.height) {
            throw std::invalid_argument("frame stride or storage is invalid");
        }

        const int output_width = config_.decoder.input_width;
        const int output_height = config_.decoder.input_height;
        const std::size_t plane = static_cast<std::size_t>(output_width) * output_height;
        input_tensor_.resize(plane * 3);
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(frame.pixels.data());
        constexpr float kInv255 = 1.0F / 255.0F;

        if (frame.width == output_width && frame.height == output_height &&
            frame.format == PixelFormat::Bgra8) {
            float* r_plane = input_tensor_.data();
            float* g_plane = r_plane + plane;
            float* b_plane = g_plane + plane;
#if defined(_M_X64)
            if (hasAvx2()) {
                const __m256i mask = _mm256_set1_epi32(0xFF);
                const __m256 inv255 = _mm256_set1_ps(kInv255);
                for (int y = 0; y < output_height; ++y) {
                    const auto* row = bytes + static_cast<std::size_t>(y) * frame.stride;
                    const std::size_t row_base = static_cast<std::size_t>(y) * output_width;
                    int x = 0;
                    for (; x + 8 <= output_width; x += 8) {
                        const __m256i bgra = _mm256_loadu_si256(
                            reinterpret_cast<const __m256i*>(row + static_cast<std::size_t>(x) * 4));
                        const __m256 fb = _mm256_mul_ps(
                            _mm256_cvtepi32_ps(_mm256_and_si256(bgra, mask)), inv255);
                        const __m256 fg = _mm256_mul_ps(
                            _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srli_epi32(bgra, 8), mask)), inv255);
                        const __m256 fr = _mm256_mul_ps(
                            _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srli_epi32(bgra, 16), mask)), inv255);
                        _mm256_storeu_ps(b_plane + row_base + x, fb);
                        _mm256_storeu_ps(g_plane + row_base + x, fg);
                        _mm256_storeu_ps(r_plane + row_base + x, fr);
                    }
                    for (; x < output_width; ++x) {
                        const auto* pixel = row + static_cast<std::size_t>(x) * 4;
                        b_plane[row_base + x] = static_cast<float>(pixel[0]) * kInv255;
                        g_plane[row_base + x] = static_cast<float>(pixel[1]) * kInv255;
                        r_plane[row_base + x] = static_cast<float>(pixel[2]) * kInv255;
                    }
                }
                return;
            }
            {
                const __m128i mask = _mm_set1_epi32(0xFF);
                const __m128 inv255 = _mm_set1_ps(kInv255);
                for (int y = 0; y < output_height; ++y) {
                    const auto* row = bytes + static_cast<std::size_t>(y) * frame.stride;
                    const std::size_t row_base = static_cast<std::size_t>(y) * output_width;
                    int x = 0;
                    for (; x + 4 <= output_width; x += 4) {
                        const __m128i bgra = _mm_loadu_si128(
                            reinterpret_cast<const __m128i*>(row + static_cast<std::size_t>(x) * 4));
                        const __m128 fb = _mm_mul_ps(
                            _mm_cvtepi32_ps(_mm_and_si128(bgra, mask)), inv255);
                        const __m128 fg = _mm_mul_ps(
                            _mm_cvtepi32_ps(_mm_and_si128(_mm_srli_epi32(bgra, 8), mask)), inv255);
                        const __m128 fr = _mm_mul_ps(
                            _mm_cvtepi32_ps(_mm_and_si128(_mm_srli_epi32(bgra, 16), mask)), inv255);
                        _mm_storeu_ps(b_plane + row_base + x, fb);
                        _mm_storeu_ps(g_plane + row_base + x, fg);
                        _mm_storeu_ps(r_plane + row_base + x, fr);
                    }
                    for (; x < output_width; ++x) {
                        const auto* pixel = row + static_cast<std::size_t>(x) * 4;
                        b_plane[row_base + x] = static_cast<float>(pixel[0]) * kInv255;
                        g_plane[row_base + x] = static_cast<float>(pixel[1]) * kInv255;
                        r_plane[row_base + x] = static_cast<float>(pixel[2]) * kInv255;
                    }
                }
                return;
            }
#else
            for (int y = 0; y < output_height; ++y) {
                const auto* row = bytes + static_cast<std::size_t>(y) * frame.stride;
                const std::size_t row_base = static_cast<std::size_t>(y) * output_width;
                for (int x = 0; x < output_width; ++x) {
                    const auto* pixel = row + static_cast<std::size_t>(x) * 4;
                    b_plane[row_base + x] = static_cast<float>(pixel[0]) * kInv255;
                    g_plane[row_base + x] = static_cast<float>(pixel[1]) * kInv255;
                    r_plane[row_base + x] = static_cast<float>(pixel[2]) * kInv255;
                }
            }
            return;
#endif
        }

        const bool is_rgbOrder = frame.format == PixelFormat::Rgb8;
        if (cached_src_w_ != frame.width || cached_dst_w_ != output_width ||
            cached_channels_ != channels) {
            x_byte_offsets_.resize(static_cast<std::size_t>(output_width));
            for (int x = 0; x < output_width; ++x) {
                const int source_x = std::min(
                    frame.width - 1,
                    static_cast<int>((static_cast<std::int64_t>(x) * frame.width) / output_width));
                x_byte_offsets_[static_cast<std::size_t>(x)] =
                    static_cast<std::size_t>(source_x) * static_cast<std::size_t>(channels);
            }
            cached_src_w_ = frame.width;
            cached_dst_w_ = output_width;
            cached_channels_ = channels;
        }
        if (cached_src_h_ != frame.height || cached_dst_h_ != output_height ||
            cached_stride_ != frame.stride) {
            y_row_offsets_.resize(static_cast<std::size_t>(output_height));
            for (int y = 0; y < output_height; ++y) {
                const int source_y = std::min(
                    frame.height - 1,
                    static_cast<int>((static_cast<std::int64_t>(y) * frame.height) / output_height));
                y_row_offsets_[static_cast<std::size_t>(y)] =
                    static_cast<std::size_t>(source_y) * static_cast<std::size_t>(frame.stride);
            }
            cached_src_h_ = frame.height;
            cached_dst_h_ = output_height;
            cached_stride_ = frame.stride;
        }
        static constexpr std::array<float, 256> kByteToNormFloat = []() constexpr {
            std::array<float, 256> lut{};
            for (std::size_t i = 0; i < 256; ++i) {
                lut[i] = static_cast<float>(i) * (1.0F / 255.0F);
            }
            return lut;
        }();
        float* r_plane = input_tensor_.data();
        float* g_plane = r_plane + plane;
        float* b_plane = g_plane + plane;
        const std::size_t* x_offsets = x_byte_offsets_.data();
        const std::size_t* y_offsets = y_row_offsets_.data();
        if (is_rgbOrder) {
            for (int y = 0; y < output_height; ++y) {
                const auto* row = bytes + y_offsets[y];
                const std::size_t row_base = static_cast<std::size_t>(y) * output_width;
                for (int x = 0; x < output_width; ++x) {
                    const auto* pixel = row + x_offsets[x];
                    r_plane[row_base + x] = kByteToNormFloat[pixel[0]];
                    g_plane[row_base + x] = kByteToNormFloat[pixel[1]];
                    b_plane[row_base + x] = kByteToNormFloat[pixel[2]];
                }
            }
        } else {
            for (int y = 0; y < output_height; ++y) {
                const auto* row = bytes + y_offsets[y];
                const std::size_t row_base = static_cast<std::size_t>(y) * output_width;
                for (int x = 0; x < output_width; ++x) {
                    const auto* pixel = row + x_offsets[x];
                    b_plane[row_base + x] = kByteToNormFloat[pixel[0]];
                    g_plane[row_base + x] = kByteToNormFloat[pixel[1]];
                    r_plane[row_base + x] = kByteToNormFloat[pixel[2]];
                }
            }
        }
    }

    OrtValue* ensureInputTensorValue() {
        const int w = config_.decoder.input_width;
        const int h = config_.decoder.input_height;
        const float* ptr = input_tensor_.data();
        if (cached_input_value_ && cached_input_ptr_ == ptr &&
            cached_input_w_ == w && cached_input_h_ == h) {
            return cached_input_value_;
        }
        if (cached_input_value_) {
            api_->ReleaseValue(cached_input_value_);
            cached_input_value_ = nullptr;
        }
        const std::array<std::int64_t, 4> dimensions{1, 3, h, w};
        OrtValue* created = nullptr;
        check(api_->CreateTensorWithDataAsOrtValue(
            memory_info_,
            input_tensor_.data(),
            input_tensor_.size() * sizeof(float),
            dimensions.data(),
            dimensions.size(),
            ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
            &created));
        cached_input_value_ = created;
        cached_input_ptr_ = ptr;
        cached_input_w_ = w;
        cached_input_h_ = h;
        return cached_input_value_;
    }

    void cleanup() noexcept {
        if (api_) {
            if (cached_input_value_) {
                api_->ReleaseValue(cached_input_value_);
                cached_input_value_ = nullptr;
            }
            if (memory_info_) {
                api_->ReleaseMemoryInfo(memory_info_);
                memory_info_ = nullptr;
            }
            if (session_) {
                api_->ReleaseSession(session_);
                session_ = nullptr;
            }
            if (session_options_) {
                api_->ReleaseSessionOptions(session_options_);
                session_options_ = nullptr;
            }
            if (env_) {
                api_->ReleaseEnv(env_);
                env_ = nullptr;
            }
        }
        append_dml_ = nullptr;
        api_ = nullptr;
        if (runtime_) {
            FreeLibrary(runtime_);
            runtime_ = nullptr;
        }
    }

    OrtDmlDetectorConfig config_;
    HMODULE runtime_ = nullptr;
    const OrtApi* api_ = nullptr;
    AppendDmlFn append_dml_ = nullptr;
    OrtEnv* env_ = nullptr;
    OrtSessionOptions* session_options_ = nullptr;
    OrtSession* session_ = nullptr;
    OrtMemoryInfo* memory_info_ = nullptr;
    OrtValue* cached_input_value_ = nullptr;
    const float* cached_input_ptr_ = nullptr;
    int cached_input_w_ = 0;
    int cached_input_h_ = 0;
    bool dml_enabled_ = false;
    std::vector<float> input_tensor_;
    std::vector<std::size_t> x_byte_offsets_;
    std::vector<std::size_t> y_row_offsets_;
    int cached_src_w_ = 0;
    int cached_src_h_ = 0;
    int cached_dst_w_ = 0;
    int cached_dst_h_ = 0;
    int cached_channels_ = 0;
    int cached_stride_ = 0;
};

} // namespace

std::unique_ptr<IObjectDetector> makeOrtDmlDetector(const OrtDmlDetectorConfig& config) {
    return std::make_unique<OrtDmlDetector>(config);
}

} // namespace pubg::ai_aim

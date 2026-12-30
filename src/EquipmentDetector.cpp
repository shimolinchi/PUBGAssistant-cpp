#include "EquipmentDetector.hpp"
#include "TextEncoding.hpp"
#include "FrameTiming.hpp"
#include "ScreenCapture.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>

#include <condition_variable>
#include <cctype>
#include <thread>
#include <opencv2/imgcodecs.hpp>
#include <stdexcept>
#include <exception>
#include "ScopeExit.hpp"

namespace pubg {

class EquipmentDetector::Slot2CoWorker {
public:
    explicit Slot2CoWorker(EquipmentDetector& owner)
        : owner_(owner), thread_([this] { loop(); }) {}

    ~Slot2CoWorker() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        cv_.notify_one();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    Slot2CoWorker(const Slot2CoWorker&) = delete;
    Slot2CoWorker& operator=(const Slot2CoWorker&) = delete;

    void startScan(const RegionLayout& layout) {
        std::lock_guard lock(mutex_);
        layout_ = &layout;
        error_ = nullptr;
        result_ = {};
        busy_ = true;
        has_job_ = true;
        cv_.notify_one();
    }

    WeaponSlotInfo waitResult() {
        std::unique_lock lock(mutex_);
        done_cv_.wait(lock, [this] { return !busy_; });
        if (error_) {
            auto err = error_;
            error_ = nullptr;
            std::rethrow_exception(err);
        }
        return std::move(result_);
    }

private:
    void loop() {
        std::unique_ptr<IFrameCapture> capture;
        while (true) {
            const RegionLayout* layout = nullptr;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [this] { return stop_ || has_job_; });
                if (stop_) {
                    return;
                }
                layout = layout_;
                has_job_ = false;
            }
            WeaponSlotInfo slot2;
            std::exception_ptr err;
            try {
                if (!capture) {
                    capture = owner_.capture_factory_();
                }
                if (!capture) {
                    throw std::runtime_error("Capture factory returned null");
                }
                slot2 = owner_.detectWeapon(*capture, 2, *layout);
            } catch (...) {
                capture.reset();
                err = std::current_exception();
            }
            {
                std::lock_guard lock(mutex_);
                result_ = std::move(slot2);
                error_ = err;
                layout_ = nullptr;
                busy_ = false;
            }
            done_cv_.notify_one();
        }
    }

    EquipmentDetector& owner_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable done_cv_;
    const RegionLayout* layout_ = nullptr;
    WeaponSlotInfo result_;
    std::exception_ptr error_;
    bool has_job_ = false;
    bool busy_ = false;
    bool stop_ = false;
    std::thread thread_;
};

EquipmentDetector::EquipmentDetector(const std::filesystem::path& templates_root, IRegionLayoutSource& regions, int fps, FrameCaptureFactory capture_factory)
    : regions_(regions), fps_(fps),
      capture_factory_(capture_factory ? std::move(capture_factory) : [] { return std::make_unique<ScreenCapture>(); }) {
    const auto root = templates_root / "equipments";
    name_templates_ = TemplateMatcher::loadGrayTemplates(root / "names");
    scope_templates_ = TemplateMatcher::loadMaskedTemplates(root / "scopes");
    grip_templates_ = TemplateMatcher::loadMaskedTemplates(root / "grips");
    muzzle_templates_ = TemplateMatcher::loadMaskedTemplates(root / "muzzles");
    stock_templates_ = TemplateMatcher::loadMaskedTemplates(root / "stocks");
    for (int i = 1; i <= 2; ++i) {
        const auto dir = root / "numbers" / std::to_string(i);
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) || ec) {
            continue;
        }
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const auto& file = *it;
            std::error_code file_ec;
            if (!file.is_regular_file(file_ec) || file_ec || !hasExtensionIgnoreCase(file.path(), L".png")) {
                continue;
            }
            cv::Mat img = TemplateMatcher::imreadUnicode(file.path(), cv::IMREAD_GRAYSCALE);
            if (!img.empty()) {
                cv::Mat resized;
                cv::resize(img, resized, {28, 28});
                number_templates_[i] = resized;
                break;
            }
        }
    }
    current_[1] = {};
    current_[2] = {};
}

EquipmentDetector::~EquipmentDetector() {
    setEnabled(false);
}

double EquipmentDetector::thresholdFor(std::string_view key) {
    if (key == "names") return 0.55;
    if (key == "scopes") return 0.65;
    if (key == "grips") return 0.4;
    if (key == "muzzles") return 0.4;
    if (key == "stocks") return 0.4;
    return 0.0;
}

bool EquipmentDetector::setEnabled(bool enabled, Callback cb) {
    std::lock_guard lifecycle_lock(lifecycle_mutex_);
    if (cb) { std::lock_guard lock(mutex_); callback_ = std::move(cb); }
    if (!enabled) {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_cv_.notify_all();
    } else if (!worker_.enabled()) {
        std::lock_guard lock(mutex_);
        stopping_ = false;
    }
    std::uint64_t reset_session = 0;
    const bool result = worker_.setEnabled(enabled, [this] { run(); }, [&] {
        active_ = false;
        reset_session = ++session_id_;
        scan_requested_ = false;
        urgent_scan_ = false;
        std::lock_guard lock(mutex_);
        confirming_until_time_ = 0.0;
        consecutive_no_numbers_ = 0;
    });
    if (reset_session != 0 && reset_session == session_id_.load()) emitStatus("closed");
    return result;
}

void EquipmentDetector::setStatusCallback(StatusCallback cb) {
    std::lock_guard lock(mutex_);
    status_callback_ = std::move(cb);
}

EquipmentDetector::Callback EquipmentDetector::callbackCopy() const {
    std::lock_guard lock(mutex_);
    return callback_;
}

void EquipmentDetector::emitStatus(const std::string& status) {
    StatusCallback cb;
    {
        std::lock_guard lock(mutex_);
        if (status == last_status_) {
            return;
        }
        last_status_ = status;
        cb = status_callback_;
    }
    if (cb) {
        cb(status);
    }
}

std::map<int, WeaponSlotInfo> EquipmentDetector::currentWeapons() const {
    std::lock_guard lock(mutex_);
    return current_;
}

std::pair<int, int> EquipmentDetector::nameTargetSize(std::string_view region_key, const RegionLayout& layout) const {
    RegionSize fallback{237, 36};
    if (!name_templates_.empty() && !name_templates_.begin()->second.empty()) {
        const auto& first = name_templates_.begin()->second.front();
        fallback = {first.cols, first.rows};
    }
    const auto size = layout.targetSize(region_key, fallback);
    return {size.width, size.height};
}

bool EquipmentDetector::detectWeaponNumber(IFrameCapture& capture, int slot, const RegionLayout& layout) {
    const std::string dyn_key = (slot == 1 || slot == 2) ? std::string{} : ("weapon" + std::to_string(slot) + "_number_region");
    const std::string_view region_key = slot == 1 ? std::string_view("weapon1_number_region")
        : (slot == 2 ? std::string_view("weapon2_number_region") : std::string_view(dyn_key));
    const auto rect = layout.region(region_key);
    if (!rect || number_templates_.empty()) {
        return false;
    }
    cv::Mat bgr = capture.grabBgr(*rect);
    if (bgr.empty()) throw std::runtime_error("Equipment number capture unavailable");
    thread_local cv::Mat resized, gray, res;
    cv::resize(bgr, resized, {32, 32});
    cv::cvtColor(resized, gray, cv::COLOR_BGR2GRAY);
    auto matchesTemplate = [&](const cv::Mat& tpl) {
        if (tpl.rows > gray.rows || tpl.cols > gray.cols) {
            return false;
        }
        cv::matchTemplate(gray, tpl, res, cv::TM_CCOEFF_NORMED);
        double max_val = 0.0;
        cv::minMaxLoc(res, nullptr, &max_val);
        return max_val >= 0.5;
    };
    if (const auto preferred = number_templates_.find(slot);
        preferred != number_templates_.end() && matchesTemplate(preferred->second)) {
        return true;
    }
    for (const auto& [tpl_slot, tpl] : number_templates_) {
        if (tpl_slot != slot && matchesTemplate(tpl)) {
            return true;
        }
    }
    return false;
}

WeaponSlotInfo EquipmentDetector::detectWeapon(IFrameCapture& capture, int slot, const RegionLayout& layout) {
    WeaponSlotInfo info;
    struct SlotRegionKeys {
        std::string_view name;
        std::string_view scope;
        std::string_view grip;
        std::string_view muzzle;
        std::string_view stock;
    };
    static constexpr SlotRegionKeys kSlot1{
        "weapon1_name_region", "weapon1_scope_region", "weapon1_grip_region",
        "weapon1_muzzle_region", "weapon1_stock_region"};
    static constexpr SlotRegionKeys kSlot2{
        "weapon2_name_region", "weapon2_scope_region", "weapon2_grip_region",
        "weapon2_muzzle_region", "weapon2_stock_region"};
    std::string dyn_name, dyn_scope, dyn_grip, dyn_muzzle, dyn_stock;
    SlotRegionKeys keys{};
    if (slot == 1) {
        keys = kSlot1;
    } else if (slot == 2) {
        keys = kSlot2;
    } else {
        const std::string prefix = "weapon" + std::to_string(slot);
        dyn_name = prefix + "_name_region";
        dyn_scope = prefix + "_scope_region";
        dyn_grip = prefix + "_grip_region";
        dyn_muzzle = prefix + "_muzzle_region";
        dyn_stock = prefix + "_stock_region";
        keys = {dyn_name, dyn_scope, dyn_grip, dyn_muzzle, dyn_stock};
    }
    if (const auto rect = layout.region(keys.name)) {
        cv::Mat bgr = capture.grabBgr(*rect);
        if (bgr.empty()) throw std::runtime_error("Equipment name capture unavailable");
        {
            auto [w, h] = nameTargetSize(keys.name, layout);
            if (w <= 0 || h <= 0) return info;
            thread_local cv::Mat resized, gray;
            cv::resize(bgr, resized, {w, h});
            cv::cvtColor(resized, gray, cv::COLOR_BGR2GRAY);
            auto [name, score] = TemplateMatcher::matchGray(gray, name_templates_);
            info.name_score = score;
            if (score >= thresholdFor("names")) {
                info.name = name;
            }
        }
    }

    if (info.name.empty()) {
        return info;
    }

    auto detectPart = [&](std::string_view region_key,
                          const std::unordered_map<std::string, std::vector<MaskedTemplate>>& templates) {
        const auto rect = layout.region(region_key);
        if (!rect) {
            return std::pair<std::string, double>{"", 0.0};
        }
        cv::Mat bgr = capture.grabBgr(*rect);
        if (bgr.empty()) throw std::runtime_error("Equipment attachment capture unavailable");
        thread_local cv::Mat part_resized;
        cv::resize(bgr, part_resized, {50, 50});
        return TemplateMatcher::matchMasked(part_resized, templates);
    };

    auto [scope, scope_score] = detectPart(keys.scope, scope_templates_);
    if (scope_score >= thresholdFor("scopes")) info.scope = scope;
    info.scope_score = scope_score;

    auto [grip, grip_score] = detectPart(keys.grip, grip_templates_);
    if (grip_score >= thresholdFor("grips")) info.grip = grip;
    info.grip_score = grip_score;

    auto [muzzle, muzzle_score] = detectPart(keys.muzzle, muzzle_templates_);
    if (muzzle_score >= thresholdFor("muzzles")) info.muzzle = muzzle;
    info.muzzle_score = muzzle_score;

    auto [stock, stock_score] = detectPart(keys.stock, stock_templates_);
    if (stock_score >= thresholdFor("stocks")) info.stock = stock;
    info.stock_score = stock_score;

    return info;
}

void EquipmentDetector::requestEquipmentConfirmation() {
    std::lock_guard lifecycle_lock(lifecycle_mutex_);
    if (!worker_.enabled()) {
        return;
    }

    {
        std::lock_guard lock(mutex_);
        active_ = true;
        ++session_id_;
        scan_requested_ = true;
        urgent_scan_ = true;
        confirming_until_time_ = nowSeconds() + 1.2;
        consecutive_no_numbers_ = 0;
    }
    wake_cv_.notify_all();
    emitStatus("confirming");
}

void EquipmentDetector::requestScan() {
    // 鼠标左键松开等外部事件触发：只在装备栏激活期间强制扫一次。
    if (worker_.enabled() && active_) {
        {
            std::lock_guard lock(mutex_);
            scan_requested_.store(true);
            urgent_scan_.store(true);
        }
        wake_cv_.notify_all();
    }
}

void EquipmentDetector::run() {
    std::unique_ptr<IFrameCapture> capture;
    Slot2CoWorker slot2_worker(*this);
    bool was_open = false;
    while (!stopping_.load() && !worker_.stopRequested()) {
        {
            std::unique_lock lock(mutex_);
            if (capture && !active_.load() && !stopping_.load() && !worker_.stopRequested()) {
                was_open = false;
                scan_requested_.store(false);
                urgent_scan_.store(false);
                wake_cv_.wait(lock, [this] {
                    return stopping_.load() || worker_.stopRequested() || active_.load();
                });
            }
            if (stopping_.load() || worker_.stopRequested()) {
                break;
            }
            urgent_scan_.store(false);
        }
        const double start = nowSeconds();
        worker_.guardedStep([&] {
            if (!capture) capture = capture_factory_();
            if (!capture) throw std::runtime_error("Capture factory returned null");
            if (!active_) {
                was_open = false;
                scan_requested_.store(false);
                return;
            }
            const std::uint64_t session_id = session_id_.load();

            const auto layout = regions_.layoutSnapshot();
            const bool n1 = detectWeaponNumber(*capture, 1, *layout);
            const bool n2 = detectWeaponNumber(*capture, 2, *layout);
            if (!active_ || session_id != session_id_.load()) {
                was_open = false;
                scan_requested_.store(false);
                return;
            }
            const bool equipment_open = n1 || n2;
            const bool forced = scan_requested_.exchange(false);
            urgent_scan_.store(false);

            if (equipment_open) {
                double confirming_until = 0.0;
                {
                    std::lock_guard lock(mutex_);
                    confirming_until = confirming_until_time_;
                    confirming_until_time_ = 0.0;
                    consecutive_no_numbers_ = 0;
                }
                if (!active_ || session_id != session_id_.load()) {
                    was_open = false;
                    return;
                }
                emitStatus("opened");
                if (!was_open || forced || confirming_until > start) {
                    scanCurrentEquipment(*capture, slot2_worker, session_id);
                }
            } else {
                double confirming_until = 0.0;
                int missing_count = 0;
                {
                    std::lock_guard lock(mutex_);
                    confirming_until = confirming_until_time_;
                    if (confirming_until <= nowSeconds()) {
                        missing_count = ++consecutive_no_numbers_;
                    }
                }
                const double now = nowSeconds();
                if (confirming_until > now) {
                    scan_requested_ = true;
                    if (active_ && session_id == session_id_.load()) {
                        emitStatus("confirming");
                    }
                } else if (missing_count >= 4) {
                    active_ = false;
                    ++session_id_;
                    scan_requested_ = false;
                    {
                        std::lock_guard lock(mutex_);
                        confirming_until_time_ = 0.0;
                        consecutive_no_numbers_ = 0;
                    }
                    emitStatus("closed");
                } else {
                    if (active_ && session_id == session_id_.load()) {
                        emitStatus("confirming");
                    }
                }
            }
            was_open = equipment_open;
        }, [&] {
            capture.reset();
            scan_requested_ = true;
            urgent_scan_.store(false);
            was_open = false;
            if (active_) emitStatus("confirming");
        });
        std::unique_lock lock(mutex_);
        if (stopping_.load() || worker_.stopRequested()) break;
        if (capture && !active_.load()) continue;
        wake_cv_.wait_for(lock, std::chrono::milliseconds(sleepMsForFps(fps_, nowSeconds() - start)), [this] {
            return stopping_.load() || worker_.stopRequested() || urgent_scan_.load();
        });
    }
}

void EquipmentDetector::scanCurrentEquipment(IFrameCapture& capture, Slot2CoWorker& slot2_worker, std::uint64_t session_id) {
    if (!active_ || session_id != session_id_.load()) {
        return;
    }
    const auto layout = regions_.layoutSnapshot();
    WeaponSlotInfo slot1;
    WeaponSlotInfo slot2;
    slot2_worker.startScan(*layout);
    std::exception_ptr slot1_error;
    try {
        slot1 = detectWeapon(capture, 1, *layout);
    } catch (...) {
        slot1_error = std::current_exception();
    }
    try {
        slot2 = slot2_worker.waitResult();
    } catch (...) {
        if (!slot1_error) {
            throw;
        }
    }
    if (slot1_error) {
        std::rethrow_exception(slot1_error);
    }
    if (layout != regions_.layoutSnapshot()) { scan_requested_ = true; return; }
    if (!active_ || session_id != session_id_.load()) {
        return;
    }
    // 只用识别到武器名的槽位覆盖旧结果；空结果（多为装备栏开合过渡帧）保留上次的好数据，
    // 避免“再次按 Tab 关闭时武器/配件凭空消失”。
    bool changed = false;
    std::map<int, WeaponSlotInfo> snapshot;
    {
        std::lock_guard lock(mutex_);
        if (!slot1.name.empty()) { current_[1] = slot1; changed = true; }
        if (!slot2.name.empty()) { current_[2] = slot2; changed = true; }
        if (changed) {
            snapshot = current_;
        }
    }
    if (changed) {
        if (auto cb = callbackCopy()) {
            cb(snapshot);
        }
    }
}

} // namespace pubg

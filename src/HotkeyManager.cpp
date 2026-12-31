#include "HotkeyManager.hpp"
#include "TextEncoding.hpp"

#include <algorithm>
#include <cwctype>
#include <iostream>

namespace pubg {

#ifdef _WIN32
std::atomic<HotkeyManager*> HotkeyManager::s_active{nullptr};
#endif

HotkeyManager::~HotkeyManager() {
    stop();
}

void HotkeyManager::addHotkey(std::string name, int vk, Callback cb) {
    addHotkey(std::move(name), vk, std::move(cb), false);
}

void HotkeyManager::addHotkey(std::string name, int vk, Callback cb, bool intercept) {
    addHotkey(std::move(name), HotkeyCombo{{}, vk}, std::move(cb), intercept);
}

void HotkeyManager::addHotkey(std::string name, HotkeyCombo combo, Callback cb) {
    addHotkey(std::move(name), std::move(combo), std::move(cb), false);
}

void HotkeyManager::addHotkey(std::string name, HotkeyCombo combo, Callback cb, bool intercept) {
    Hotkey hk;
    hk.name = std::move(name);
    hk.mouse = isMouseKey(combo.key);
    hk.combo = std::move(combo);
    hk.callback = std::move(cb);
    // 鼠标键无法被键盘钩子拦截，强制不拦截。
    hk.intercept = intercept && !hk.mouse;
    std::lock_guard lock(mutex_);
    if (hk.intercept) has_custom_intercept_ = true;
    hotkeys_.push_back(std::move(hk));
}

void HotkeyManager::addStateWatcher(std::string name, int vk, StateCallback cb) {
    Hotkey hk;
    hk.name = std::move(name);
    hk.combo = HotkeyCombo{{}, vk};
    hk.state_callback = std::move(cb);
    hk.state_mode = true;
    hk.mouse = isMouseKey(vk);
    hk.intercept = false;
    std::lock_guard lock(mutex_);
    hotkeys_.push_back(std::move(hk));
}

void HotkeyManager::setPassthroughProcess(std::string exe) {
    std::wstring wide_lower = widen(exe);
    for (wchar_t& ch : wide_lower) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    std::lock_guard lock(mutex_);
    passthrough_exe_ = std::move(exe);
    passthrough_exe_lower_wide_ = std::move(wide_lower);
    ++passthrough_generation_;
}

void HotkeyManager::start() {
    if (callback_owner_ == this) return; // Host restarts after the callback returns.
    std::lock_guard control(control_mutex_);
    if (running_) return;
    joinWorkers();
    {
        std::lock_guard lock(mutex_);
        for (auto& hotkey : hotkeys_) hotkey.was_down = false;
#ifdef _WIN32
        keyboard_.reset();
        resetPhysicalBitsLocked();
        hook_ready_ = false;
        mouse_hook_ready_ = false;
        hook_initialized_ = false;
#endif
    }
    running_ = true;
    try {
#ifdef _WIN32
        hook_worker_ = std::thread(&HotkeyManager::hookLoop, this);
#endif
        poll_worker_ = std::thread(&HotkeyManager::pollLoop, this);
    } catch (...) {
        requestStop();
        joinWorkers();
        throw;
    }
}

void HotkeyManager::requestStop() noexcept {
    running_ = false;
    wake_.notify_all();
#ifdef _WIN32
    const auto id = hook_thread_id_.load();
    if (id) PostThreadMessage(id, WM_QUIT, 0, 0);
#endif
}

void HotkeyManager::joinWorkers() {
    if (poll_worker_.joinable()) poll_worker_.join();
#ifdef _WIN32
    if (hook_worker_.joinable()) hook_worker_.join();
#endif
    std::lock_guard lock(queue_mutex_);
    queue_.clear();
}

void HotkeyManager::stop() {
    if (callback_owner_ == this) { requestStop(); return; }
    std::lock_guard control(control_mutex_);
    requestStop();
    joinWorkers();
    std::lock_guard lock(mutex_);
    for (auto& hotkey : hotkeys_) hotkey.was_down = false;
    // Preserve the last physical snapshot for action cleanup after callbacks
    // stop. A subsequent start resets it before accepting any new events.
}

void HotkeyManager::invoke(const Callback& callback) noexcept {
    if (!running_ || !callback) return;
    try { callback(); }
    catch (const std::exception& error) { std::cerr << "[hotkey] callback: " << error.what() << '\n'; }
    catch (...) { std::cerr << "[hotkey] unknown callback failure\n"; }
}

bool HotkeyManager::isRunning() const {
    return running_;
}

bool HotkeyManager::physicalTrackingReady() const noexcept {
#ifdef _WIN32
    return running_ && hook_ready_ && mouse_hook_ready_;
#else
    return false;
#endif
}

bool HotkeyManager::physicalKeyDown(int vk) {
#ifdef _WIN32
    if (vk <= 0 || vk >= 256) return false;
    const auto word = static_cast<std::size_t>(vk) >> 6;
    const std::uint64_t mask = std::uint64_t{1} << (vk & 63);
    return (physical_key_bits_[word].load(std::memory_order_acquire) & mask) != 0;
#else
    return InputController::isKeyDown(vk);
#endif
}

void HotkeyManager::clear() {
    stop();
    std::lock_guard lock(mutex_);
    hotkeys_.clear();
    has_custom_intercept_ = false;
}

bool HotkeyManager::isMouseKey(int vk) const {
    return vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON ||
           vk == VK_XBUTTON1 || vk == VK_XBUTTON2;
}

bool HotkeyManager::isFunctionKey(int vk) {
    // F1~F12：程序运行期间这些键一律被钩子吞掉，仅本程序可见。
    return vk >= VK_F1 && vk <= VK_F12;
}

void HotkeyManager::enqueue(std::function<void()> fn) {
    {
        std::lock_guard lock(queue_mutex_);
        queue_.push_back(std::move(fn));
    }
    wake_.notify_one();
}

void HotkeyManager::pollLoop() {
    // Native hooks queue ordered edges; polling is only the unavailable-hook fallback.
    callback_owner_ = this;
    while (running_) {
        bool need_fallback_polling = true;
#ifdef _WIN32
        need_fallback_polling = !(hook_initialized_.load() && hook_ready_.load() && mouse_hook_ready_.load());
#endif
        if (need_fallback_polling) {
            std::vector<Callback> callbacks;
            std::vector<std::pair<StateCallback, bool>> state_callbacks;
            {
                std::lock_guard lock(mutex_);
                const auto keyDown = [this](int key) {
#ifdef _WIN32
                    if ((isMouseKey(key) && mouse_hook_ready_) || (!isMouseKey(key) && hook_ready_))
                        return keyboard_.down(key);
#endif
                    return InputController::isKeyDown(key);
                };
                for (auto& hk : hotkeys_) {
                    if (!hk.combo.key) continue;
#ifdef _WIN32
                    if (!hook_initialized_ || (hk.mouse ? mouse_hook_ready_.load() : hook_ready_.load())) {
                        continue;
                    }
#endif
                    bool down = keyDown(hk.combo.key);
                    for (const int modifier : hk.combo.modifiers) {
                        if (!keyDown(modifier)) {
                            down = false;
                            break;
                        }
                    }
#ifdef _WIN32
                    if (down && !hk.mouse && !hk.state_mode) {
                        const int modifiers[] = {VK_CONTROL, VK_SHIFT, VK_MENU};
                        for (const int modifier : modifiers) {
                            const bool required = std::find(hk.combo.modifiers.begin(), hk.combo.modifiers.end(), modifier) != hk.combo.modifiers.end();
                            if (!required && keyDown(modifier)) {
                                down = false;
                                break;
                            }
                        }
                    }
#endif
                    if (hk.state_mode && down != hk.was_down && hk.state_callback) {
                        state_callbacks.emplace_back(hk.state_callback, down);
                    } else if (!hk.state_mode && down && !hk.was_down && hk.callback) {
                        callbacks.push_back(hk.callback);
                    }
                    hk.was_down = down;
                }
            }
            for (const auto& [cb, state] : state_callbacks) {
                invoke([&] { if (cb) cb(state); });
            }
            for (const auto& cb : callbacks) {
                invoke(cb);
            }
        }
        // Run keyboard and mouse callbacks off the hook thread.
        std::deque<std::function<void()>> pending;
        {
            std::lock_guard lock(queue_mutex_);
            pending.swap(queue_);
        }
        for (auto& fn : pending) {
            invoke(fn);
        }
        std::unique_lock wait(queue_mutex_);
#ifdef _WIN32
        if (hook_initialized_.load() && hook_ready_.load() && mouse_hook_ready_.load()) {
            wake_.wait(wait, [this] {
                return !queue_.empty() || !running_ || !hook_ready_.load() || !mouse_hook_ready_.load();
            });
            continue;
        }
#endif
        wake_.wait_for(wait, std::chrono::milliseconds(12), [this] { return !queue_.empty() || !running_; });
    }
    callback_owner_ = nullptr;
}

#ifdef _WIN32

void HotkeyManager::syncPhysicalBitLocked(int vk) noexcept {
    if (vk <= 0 || vk >= 256) return;
    const auto word = static_cast<std::size_t>(vk) >> 6;
    const std::uint64_t mask = std::uint64_t{1} << (vk & 63);
    if (keyboard_.down(vk)) {
        physical_key_bits_[word].fetch_or(mask, std::memory_order_release);
    } else {
        physical_key_bits_[word].fetch_and(~mask, std::memory_order_release);
    }
}

void HotkeyManager::resetPhysicalBitsLocked() noexcept {
    for (auto& word : physical_key_bits_) {
        word.store(0, std::memory_order_release);
    }
}

bool HotkeyManager::checkForegroundPidLocked(
    std::unique_lock<std::mutex>& lock,
    HWND foreground,
    DWORD pid) {
    if (passthrough_exe_lower_wide_.empty()) return false;
    if (foreground == foreground_window_ && pid == foreground_pid_ &&
        passthrough_generation_ == foreground_target_generation_) {
        return foreground_match_;
    }
    const std::wstring wanted_lower = passthrough_exe_lower_wide_;
    const std::uint64_t target_generation = passthrough_generation_;
    lock.unlock();

    bool matches = false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process) {
        wchar_t path[1024];
        DWORD size = static_cast<DWORD>(std::size(path));
        const bool queried = QueryFullProcessImageNameW(process, 0, path, &size) != FALSE;
        CloseHandle(process);
        if (queried) {
            const std::wstring_view full(path, size);
            const auto slash = full.find_last_of(L"\\/");
            const std::wstring_view base = slash == std::wstring_view::npos ? full : full.substr(slash + 1);
            matches = base.size() == wanted_lower.size() &&
                std::equal(base.begin(), base.end(), wanted_lower.begin(), [](wchar_t a, wchar_t b) {
                    return static_cast<wchar_t>(std::towlower(a)) == b;
                });
        }
    }

    lock.lock();
    if (passthrough_generation_ == target_generation) {
        foreground_window_ = foreground;
        foreground_pid_ = pid;
        foreground_target_generation_ = target_generation;
        foreground_match_ = matches;
    }
    return matches;
}

bool HotkeyManager::foregroundMatches(bool allow_self) {
    const HWND foreground = GetForegroundWindow();
    if (!foreground) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(foreground, &pid);
    if (pid == GetCurrentProcessId()) return allow_self;
    if (!pid) return false;
    std::unique_lock lock(mutex_);
    return checkForegroundPidLocked(lock, foreground, pid);
}

bool HotkeyManager::isGameForeground() { return foregroundMatches(false); }

bool HotkeyManager::onPhysicalEvent(int vk, bool down) {
    if (vk < 0 || vk >= 256) return false;

    const int norm = KeyboardState::normalized(vk);
    const bool fn_key = isFunctionKey(vk);
    HWND fg_hwnd = nullptr;
    DWORD fg_pid = 0;
    if (fn_key) {
        fg_hwnd = GetForegroundWindow();
        if (fg_hwnd) {
            GetWindowThreadProcessId(fg_hwnd, &fg_pid);
        }
    }

    constexpr std::size_t kInlineCallbackCapacity = 4;
    std::array<Callback, kInlineCallbackCapacity> inline_fire{};
    std::size_t inline_fire_count = 0;
    std::vector<Callback> overflow_fire;

    std::array<std::pair<StateCallback, bool>, kInlineCallbackCapacity> inline_states{};
    std::size_t inline_state_count = 0;
    std::vector<std::pair<StateCallback, bool>> overflow_states;

    bool intercept = false;
    {
        std::unique_lock lock(mutex_);
        if (fn_key) {
            // F1~F12 默认吞掉，但当前台是游戏或本程序自身时放行，
            // 让游戏能收到 F8 开火、本程序能录制 F 键。
            bool fg_matches = false;
            if (fg_hwnd && fg_pid) {
                fg_matches = (fg_pid == GetCurrentProcessId())
                    ? true
                    : checkForegroundPidLocked(lock, fg_hwnd, fg_pid);
            }
            intercept = !fg_matches;
        }
        if (keyboard_.down(vk) == down) {
            // Fast-path OS auto-repeat WM_KEYDOWN events on already-held keys:
            // physical bitmask and combo states are unchanged, so skip atomic RMWs and combo scans.
            if (has_custom_intercept_ && !intercept) {
                for (const auto& hk : hotkeys_) {
                    if (hk.intercept && (hk.combo.key == vk || hk.combo.key == norm)) {
                        intercept = true;
                        break;
                    }
                }
            }
            return intercept;
        }
        const bool press_edge = down;
        keyboard_.update(vk, down);
        syncPhysicalBitLocked(vk);
        if (norm != vk) {
            syncPhysicalBitLocked(norm);
        }

        for (auto& hk : hotkeys_) {
            if (!hk.combo.key) continue;
            const bool main_event = hk.combo.key == vk || hk.combo.key == norm;

            if (hk.state_mode) {
                const bool now = keyboard_.comboDown(hk.combo.key, hk.combo.modifiers, false);
                if (now != hk.was_down) {
                    if (hk.state_callback) {
                        if (inline_state_count < kInlineCallbackCapacity) {
                            inline_states[inline_state_count++] = {hk.state_callback, now};
                        } else {
                            overflow_states.emplace_back(hk.state_callback, now);
                        }
                    }
                    hk.was_down = now;
                }
                if (main_event && hk.intercept) intercept = true;
            } else {
                const bool now = keyboard_.comboDown(hk.combo.key, hk.combo.modifiers, !hk.mouse);
                if (now && !hk.was_down && (hk.mouse || (main_event && press_edge)) && hk.callback) {
                    if (inline_fire_count < kInlineCallbackCapacity) {
                        inline_fire[inline_fire_count++] = hk.callback;
                    } else {
                        overflow_fire.push_back(hk.callback);
                    }
                }
                hk.was_down = now;
                if (main_event && hk.intercept) intercept = true;
            }
        }
    }
    if (inline_fire_count > 0 || inline_state_count > 0) {
        {
            std::lock_guard qlock(queue_mutex_);
            for (std::size_t i = 0; i < inline_fire_count; ++i) {
                queue_.push_back(std::move(inline_fire[i]));
            }
            for (auto& cb : overflow_fire) {
                queue_.push_back(std::move(cb));
            }
            for (std::size_t i = 0; i < inline_state_count; ++i) {
                auto cb = std::move(inline_states[i].first);
                const bool st = inline_states[i].second;
                queue_.emplace_back([cb = std::move(cb), st] { if (cb) cb(st); });
            }
            for (auto& [cb, st] : overflow_states) {
                queue_.emplace_back([cb = std::move(cb), st] { if (cb) cb(st); });
            }
        }
        wake_.notify_one();
    }
    return intercept;
}

LRESULT CALLBACK HotkeyManager::lowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode != HC_ACTION) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }
    HotkeyManager* self = s_active.load(std::memory_order_acquire);
    if (self) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (kb && (kb->flags & LLKHF_INJECTED)) {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }
        const bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        const bool up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
        if (down || up) {
            if (self->onPhysicalEvent(static_cast<int>(kb->vkCode), down)) {
                // 吞掉该按键：系统和其它程序都收不到。
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

LRESULT CALLBACK HotkeyManager::lowLevelMouseProc(int code, WPARAM message, LPARAM parameter) {
    // Fast-path 1000-8000 Hz gaming mouse move/wheel events without atomic loads or struct reads.
    if (code != HC_ACTION || message == WM_MOUSEMOVE || message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) {
        return CallNextHookEx(nullptr, code, message, parameter);
    }
    HotkeyManager* self = s_active.load(std::memory_order_acquire);
    if (self) {
        const auto* event = reinterpret_cast<const MSLLHOOKSTRUCT*>(parameter);
        if (event && !(event->flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED))) {
            int key = 0;
            bool down = false;
            switch (message) {
            case WM_LBUTTONDOWN: down = true; [[fallthrough]];
            case WM_LBUTTONUP: key = VK_LBUTTON; break;
            case WM_RBUTTONDOWN: down = true; [[fallthrough]];
            case WM_RBUTTONUP: key = VK_RBUTTON; break;
            case WM_MBUTTONDOWN: down = true; [[fallthrough]];
            case WM_MBUTTONUP: key = VK_MBUTTON; break;
            case WM_XBUTTONDOWN: down = true; [[fallthrough]];
            case WM_XBUTTONUP:
                if (HIWORD(event->mouseData) == XBUTTON1) key = VK_XBUTTON1;
                else if (HIWORD(event->mouseData) == XBUTTON2) key = VK_XBUTTON2;
                break;
            default:
                break;
            }
            if (key) self->onPhysicalEvent(key, down);
        }
    }
    // Physical tracking never intercepts mouse input or performs business work.
    return CallNextHookEx(nullptr, code, message, parameter);
}

void HotkeyManager::hookLoop() {
    // Create the message queue before publishing its id. stop() can now post
    // WM_QUIT even when it races hook initialization.
    MSG msg{};
    PeekMessage(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    hook_thread_id_ = GetCurrentThreadId();
    HotkeyManager* expected = nullptr;
    const bool owner = s_active.compare_exchange_strong(expected, this);
    if (owner && running_) {
        hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, &HotkeyManager::lowLevelKeyboardProc,
                                 GetModuleHandleW(nullptr), 0);
        mouse_hook_ = SetWindowsHookExW(WH_MOUSE_LL, &HotkeyManager::lowLevelMouseProc,
                                       GetModuleHandleW(nullptr), 0);
        if (mouse_hook_) {
            for (int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2})
                if (InputController::isKeyDown(key)) onPhysicalEvent(key, true);
        }
    }
    hook_ready_ = hook_ != nullptr;
    mouse_hook_ready_ = mouse_hook_ != nullptr;
    hook_initialized_ = true;
    wake_.notify_all();
    if (!hook_ready_ && running_) {
        std::cerr << "[hotkey] Hook unavailable; falling back to polling.\n";
    }
    if (!mouse_hook_ready_ && running_)
        std::cerr << "[hotkey] Physical mouse tracking unavailable; active input remains blocked.\n";
    while (running_ && GetMessage(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    if (hook_) { UnhookWindowsHookEx(hook_); hook_ = nullptr; }
    if (mouse_hook_) { UnhookWindowsHookEx(mouse_hook_); mouse_hook_ = nullptr; }
    hook_ready_ = false;
    mouse_hook_ready_ = false;
    wake_.notify_all();
    if (owner) s_active = nullptr;
    hook_thread_id_ = 0;

}

#else

bool HotkeyManager::isGameForeground() {
    return false;
}

#endif  // _WIN32

} // namespace pubg

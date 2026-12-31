#pragma once

#include "InputController.hpp"
#include "KeyboardState.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>
#include <deque>
#include <condition_variable>
#include <mutex>

namespace pubg {

// 全局热键管理器。
// 键盘热键使用 WH_KEYBOARD_LL；WH_MOUSE_LL 只记录物理按钮、不拦截鼠标。
// 物理键鼠边沿按顺序投递到工作线程，模拟输入不会成为玩家的物理按键状态。
// 非 Windows 平台退化为纯轮询，仅用于语法检查。
class HotkeyManager {
public:
    // 热键触发回调。只在“刚按下”的边沿触发一次。
    using Callback = std::function<void()>;
    using StateCallback = std::function<void(bool)>;

    // 一个全局热键组合。modifiers 保存 Ctrl/Shift/Alt，key 保存主键。
    struct HotkeyCombo {
        std::vector<int> modifiers;
        int key = 0;
    };

    // 析构时停止所有后台线程并卸载钩子。
    ~HotkeyManager();

    // 注册一个热键。name 只用于调试识别，vk 是 Win32 虚拟键码。
    // intercept=true 时该键会被钩子吞掉，仅本程序可见（仅对键盘键有效）。
    void addHotkey(std::string name, int vk, Callback cb);
    void addHotkey(std::string name, int vk, Callback cb, bool intercept);

    // 注册组合热键，例如 <ctrl>+<shift>+m。只在主键刚按下时触发。
    void addHotkey(std::string name, HotkeyCombo combo, Callback cb);
    void addHotkey(std::string name, HotkeyCombo combo, Callback cb, bool intercept);

    // 注册一个按下/松开状态监听。投掷键、鼠标键桥接等需要按下和释放两个边沿。
    // 状态监听一律放行按键（不拦截），避免影响游戏内同名按键。
    void addStateWatcher(std::string name, int vk, StateCallback cb);

    // 设置“放行进程”可执行名（如 "TslGame.exe"）。当该进程或本程序自身处于前台时，
    // F 键不被吞掉，从而游戏能正常收到 F8 等按键、本程序也能录制 F 键；
    // 前台是其它程序时 F 键仍被吞，系统/其它程序收不到。留空表示无条件吞 F 键。
    void setPassthroughProcess(std::string exe);

    // 启动后台线程并安装物理键盘/鼠标钩子。
    void start();

    // 停止后台线程并卸载钩子。
    void stop();

    // 当前是否处于运行状态。
    [[nodiscard]] bool isRunning() const;

    // 查询钩子看到的物理按键；停止时保留最后快照供动作清理，下次启动重新初始化。
    [[nodiscard]] bool physicalKeyDown(int vk);

    // 严格判断当前前台窗口是否属于 setPassthroughProcess() 指定的游戏进程。
    // 本程序自身处于前台时返回 false，供主动鼠标控制做安全门控。
    [[nodiscard]] bool isGameForeground();
    [[nodiscard]] bool physicalTrackingReady() const noexcept;

    // 清空所有已注册热键。重载配置时在 stop() 后调用。
    void clear();

private:
    void requestStop() noexcept;
    void joinWorkers();
    void invoke(const Callback& callback) noexcept;
    inline static thread_local HotkeyManager* callback_owner_ = nullptr;
    std::mutex control_mutex_;
    static bool isFunctionKey(int vk);
    bool isMouseKey(int vk) const;

    // 单个热键状态。
    struct Hotkey {
        std::string name;
        HotkeyCombo combo;
        Callback callback;
        StateCallback state_callback;
        bool was_down = false;
        bool state_mode = false;
        bool intercept = false;  // 触发时吞掉按键（仅键盘键有效）。
        bool mouse = false;      // 主键是鼠标按钮，需走轮询。
    };

    // 把钩子线程产生的回调投递到队列，由 pollLoop 排空执行，避免在钩子线程里做重活。
    void enqueue(std::function<void()> fn);

    // 分发键盘与鼠标回调；钩子不可用时轮询。
    // 非 Windows 平台退化为对所有键的全量轮询。
    void pollLoop();

#ifdef _WIN32
    // 钩子线程：安装钩子并跑消息循环。
    void hookLoop();
    static LRESULT CALLBACK lowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK lowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam);
    // 处理单个键盘事件，返回 true 表示吞掉该键。
    bool onPhysicalEvent(int vk, bool down);
    // 在当前已知按键状态下判断组合是否成立。
    // 前台窗口是否属于“放行进程”或本程序自身（此时 F 键不吞）。按 hwnd 缓存结果。
    bool foregroundMatches(bool allow_self);
    bool checkForegroundPidLocked(std::unique_lock<std::mutex>& lock, HWND foreground, DWORD pid);
#endif

    std::vector<Hotkey> hotkeys_;
    bool has_custom_intercept_ = false;
    std::mutex mutex_;
    std::atomic_bool running_{false};

    // 钩子线程投递、pollLoop 排空的回调队列。
    std::mutex queue_mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> queue_;

    // 鼠标轮询 + 回调执行线程。
    std::thread poll_worker_;

    // 前台为该进程或本程序自身时放行 F 键（受 mutex_ 保护）。
    std::string passthrough_exe_;
    std::wstring passthrough_exe_lower_wide_;
    std::uint64_t passthrough_generation_ = 0;

#ifdef _WIN32
    std::thread hook_worker_;
    HHOOK hook_ = nullptr;
    HHOOK mouse_hook_ = nullptr;
    std::atomic_bool hook_ready_{false};
    std::atomic_bool mouse_hook_ready_{false};
    std::atomic_bool hook_initialized_{false};
    std::atomic_ulong hook_thread_id_{0};
    // Cached process identity is keyed by window, PID and configured target.
    // Readers and configuration changes share mutex_.
    HWND foreground_window_ = nullptr;
    DWORD foreground_pid_ = 0;
    std::uint64_t foreground_target_generation_ = 0;
    bool foreground_match_ = false;
    // 由钩子事件维护的权威按键状态（含 Ctrl/Shift/Alt 的左右归并到通用键）。
    KeyboardState keyboard_;
    // 256-bit 无锁镜像，供高频压枪/迫击炮/AI 线程零锁读取 physicalKeyDown()，避免与 WH_*_LL 钩子线程争用 mutex_。
    std::array<std::atomic<std::uint64_t>, 4> physical_key_bits_{};
    void syncPhysicalBitLocked(int vk) noexcept;
    void resetPhysicalBitsLocked() noexcept;
    // 当前持有钩子、供静态钩子过程回调的实例。
    static std::atomic<HotkeyManager*> s_active;
#endif
};

} // namespace pubg

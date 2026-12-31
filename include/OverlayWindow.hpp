#pragma once

#include "OverlayCommand.hpp"
#include "VirtualKeys.hpp"
#include <atomic>
#include <mutex>
#include <vector>

namespace pubg {

// Win32 透明置顶 HUD 窗口，对应 Python 版多个 Tkinter Toplevel overlay。
// 使用逐像素 alpha；创建/重建及最终关闭由窗口所属线程负责，关闭前先停止生产者。
class OverlayWindow {
public:
    // 构造时不创建窗口，create 成功后才有 hwnd。
    OverlayWindow();

    // 析构时销毁 Win32 窗口。
    ~OverlayWindow();

    // 创建全屏或指定尺寸 overlay。click_through=true 时鼠标事件穿透到游戏窗口。
    bool create(const std::wstring& title, int width, int height, bool click_through = true);
    bool create(const std::wstring& title, int width, int height, bool click_through,
                bool exclude_from_capture);
    bool createAt(const std::wstring& title, int left, int top, int width, int height,
                  bool click_through = true, bool exclude_from_capture = true);

    // 显示或隐藏窗口。
    void show(bool visible);

    // 替换当前绘制命令并触发重绘。
    void setCommands(std::vector<OverlayCommand> commands);

    // 清空 HUD 内容。
    void clear();

    // 主动关闭底层 Win32 窗口。退出时先调用它，避免后台线程残留的重绘消息继续访问旧句柄。
    void close();

    // 仅处理本 overlay 的窗口消息，避免重入同线程的 Qt/其他窗口回调。
    void pumpMessages();

    // 窗口是否已经成功创建。
    [[nodiscard]] bool created() const noexcept;

private:
#ifdef _WIN32
    // Win32 窗口过程，转发 WM_PAINT 到 paint()。
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    // 根据 commands_ 执行实际 GDI 绘制。
    void paint();
    void renderLayered();
    void requestRender();
    bool isOwnerThread() const;
    std::atomic<HWND> hwnd_{nullptr};
    std::atomic<DWORD> owner_thread_id_{0};
    std::atomic_bool destroying_{false};
    std::atomic_bool render_pending_{false};
    std::atomic_int visible_state_{-1};
    RECT window_dirty_{0, 0, 0, 0};
    bool initial_frame_rendered_ = false;
#endif
    std::mutex mutex_;
    std::vector<OverlayCommand> commands_;
    bool has_submitted_commands_ = false;
    int width_ = 0;
    int height_ = 0;
    int left_ = 0;
    int top_ = 0;
};

} // namespace pubg

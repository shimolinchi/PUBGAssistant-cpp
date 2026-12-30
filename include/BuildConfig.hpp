#pragma once

// 主动控制键盘/鼠标功能的编译期总开关。
// 1 = 编译完整功能（压枪、投掷自动操作等，当前默认行为）。
// 0 = 编译期排除所有主动控制键鼠的行为，仅保留显示/测距。
#ifndef PUBG_ENABLE_INPUT_CONTROL
#define PUBG_ENABLE_INPUT_CONTROL 1
#endif
#if PUBG_ENABLE_INPUT_CONTROL != 0 && PUBG_ENABLE_INPUT_CONTROL != 1
#error PUBG_ENABLE_INPUT_CONTROL must be 0 or 1
#endif

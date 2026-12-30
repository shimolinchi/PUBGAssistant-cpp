# PUBGAssistant-cpp Project Memory

## 本地记录入口

- 所有重构要求、计划、进度、缺陷、测试与后续工作统一记录在本机 `temp/refactor/README.md` 及关联文件；开始重构前读取该入口。详细记录与候选包仅在已被Git本地排除的temp目录，不提交或上传GitHub。本文件只保留入口，不重复模块进度。
- 既有详细项目历史已无损归档到本机 `temp/refactor/context/project-history-20261201.md`；声音研究的正式协议/报告同时在PUBGAudio模块docs与outputs/reports。需要历史参数、测量或备份位置时先查档案并核验现状。

- 当前键鼠 I/O 迁移顺序以本机 `temp/refactor/PLAN.md` 为准。上一轮重构的交接以本机 `temp/refactor/FINAL_REPORT.md` 和 `UNIFIED_ACCEPTANCE.md` 为准；代码/自动检查与游戏验收分开登记，不能把自动通过或候选包存在写成实战通过。设置内部重构由用户另行规划。

- 逐项验收操作与实际结果分别见本机 `temp/refactor/STEPWISE_ACCEPTANCE.md`、`LIVE_ACCEPTANCE_RESULTS.md`；只记录已观察的案例，未测保留待验收。
- 区域最新决定与预览接入见本机`temp/refactor/modules/M03-auto-preview.md`：暂缓手工标定，使用现有自动分辨率布局；候选/证据入口随该记录核验，不从旧包恢复配置。

## 工作与构建约定

- 主目录 `C:/Projects/PUBGAssistant-cpp`；保护原有本地/未跟踪变更。仅MSVC x64 Release应用/测试预设，禁止clang；临时构建放项目内。源码批次若明确暂停编译则遵守，后续明确开始构建可解除。
- 用户指定最新程序统一放`release/PUBGAssistant-cpp.exe`，参数权威源为release/config；所有枪只维护其中recoil_settings.json，其他配置仍分文件。编译先备份并同步到根assets/config与内部构建，发布保留备份/hash/失败回滚；不再自动选旧候选或.build参数。流程与实测进度见temp/refactor/modules/release-config-workflow.md；点位模板更新待完成。
- 完整包包含DLL/platforms/assets/config/ai_aim_runtime。项目依赖`.build/debug/vcpkg_installed`内的Release库，不可整删。资源同步到EXE旁；测试与应用用隔离构建目录。
- 保留`cmake/msvc_ninja_dependencies.cmake`的ENCODING NONE包含前缀探测修复，避免中文showIncludes导致漏记头依赖/混用ABI；旧增量成功不能证明依赖正确。
- 没有提交或推送授权时不自动发布。历史同步授权仅适用于当时明确批次；子模块需先发布子提交再更新父gitlink。媒体/数据集/模型权重/凭据/私人导出保持本地。

## AI、输入与界面不变量

- AI瞄准为第四独立开关，每次启动off，RMB按住激活；复用现有识别、游戏状态、HUD和MouseMotionDispatcher，不重复识别、不接自动开火。默认F1识别/F2距离/F3压枪/F4 AI/F5地图；用户绑定优先，缺失动作默认键被占就留空显示未设置。
- AI输出须启用、支持武器/姿态、RMB、游戏前台、新鲜帧且无阻挡菜单；Escape及软件光标门控失败关闭。配置开关或模拟位移不等于游戏已收到输入。生产ORT/DirectML/model验证有界路径、PE、大小与SHA；不静默CPU回退。
- AiAimSettings独立schema1序列化，普通Config.save不改AI文件；保留未知字段/精度。保存并应用先原子落盘，再用同一校验快照应用；draft/reset/reload不应用，外部改写冲突必须可重试。配置/会话代际隔离旧结果；换设备只重建AI runtime。
- AI与压枪共用dispatcher相加；先对比纯压枪/AI叠加排查过补偿，不擅改用户曲线。开火暂停AI纵向仅清开火中的AI Y。M762/RPD为原生全自动，auto_fire表示生成连续点击；RPD用M249曲线作可调基准。不能默认按4K分辨率倍增压枪。
- HUD固定文字“自瞄”红关/黄开未识别/绿已识别，颜色不代表可输出；高倍镜门控按镜类型。目标框默认关，用同一不可变识别快照与真实ROI坐标，拒绝畸形/未来/过期帧，暂停/错误/失焦清框；非敌友识别。
- HUD fps表示AI有效推理完成频率（含空目标），不等于游戏/截图/武器频率；500ms窗口、1s过期，启停/配置/错误归零。关停先join生产者再销毁依赖，MainWindow保活；Overlay仅泵自己的窗口消息。
- 参数编辑不能擅改算法/隐藏项；显示字体保留double，10–22步长0.1、16ms合并预览，关闭/隐藏刷新；读取设置不写盘。Popup滚轮不改变SpinBox/Slider/ComboBox值，转给滚动容器，保留键盘/拖动。
- 用户4K/150%DPI、F8开火的历史问题：已保存3840×2160标定必须保留；MK47/M16脉冲至少30ms，解除立即释放且不补发过期边沿。历史模拟回归不等于实际训练场通过；实时问题查当前EXE、配置、输入与输出链。

## 声音研究

- 独立`modules/PUBGAudio`，public main；本机pubg Anaconda、torch/RTX5070Ti16GB。v6冻结训练已完成，模型/报告及原素材保留，不重复启动训练或生成大数据集。v6.1目前是生成脚本/协议准备状态；不能说新数据已生成。
- v6是同原声库合成的新场景划分，非独立录音/实战精度。数据/模型/素材身份、分组和条件检测/角误差口径查归档与模块报告，不靠旧聊天推断当前文件状态。
- raw_external_tracks每100ms有多槽多类原始输出；绘制前核查activity过滤、同类ADPIT去重、低模长方向和时序累计。区分低分显示问题与高分跨类/自他误报，保留合理混声，不能直接归咎网络容量。
- 置信度用二元真值+mask和独立场景拟合，绑定确切权重；未经校准概率为null，位置可信度另计，不能把raw sigmoid当可靠概率。旧冻结数据不追溯改写。
- 原素材只读，派生数据分目录；训练/试听/实战与源名称证据分开。v1/v2已退休，保留源依赖/共享HRIR及元数据，不能作为完整训练集。Ubuntu迁移仍需实际SSH目标信息，未因计划自动上传。

旧项目手持图标实验详见 temp/refactor/modules/weapon-icon-model.md。
应用统一从 `release/PUBGAssistant-cpp.exe` 启动，正式构建直接发布含 HDR 修复的同名程序。武器图标原图默认在 `datasets/weapon-icons/raw`，增强数据及划分在 `datasets/weapon-icons/generated`。
- 2026-12-04用户授权删除此前全部脚步/混合音频生成数据，本地盘点41目标13699文件约39.567GiB（旧v3、v6/预检/特征缓存、试听/压缩副本）；sources/HRIR/原素材/模型保留，9648文件哈希在outputs/generated-audio-cleanup-20261204/plan.json。先归档生成记录generation-records.zip 13.89MiB并校验。批量PowerShell递归删除被自动审批策略拒绝，未绕过、未删除，复查41目标全部仍在；result.json记录blocked。用户再次确认后同工具仍被策略拒绝；准备cleanup-approved.ps1供用户手动运行，语法通过但未执行，不能报告已清理。服务器旧数据10/14已删除的凭据仍在，未重新连服务器。当前本机v3/v6数据仍存在，不能按旧退休记录推断已清空。
武器图标训练默认使用 raw 中全部实拍及增强；其他地图单独保存于 datasets/weapon-icons/ood/<地图名>，仅用于独立 OOD 评测。当前全量权重为 39 类实拍、181×70 MobileNetV3-Small；8,409 张原图各生成 10 张增强，固定 28 轮。模型发布与训练原图回测见 temp/refactor/evidence/mobile-39class-20261214/RESULTS.md，独立 OOD 待测。
神经网络训练统一从 train/README.md 查找。武器图标实现在 train/weapon_icons，声音入口在 train/audio，音频实现由 PUBGAudio 子模块维护。

# 神经网络训练

| 任务 | 入口 | 用途 |
|---|---|---|
| 武器图标数据增强 | [augment_mobile_icons.py](weapon_icons/augment_mobile_icons.py) | 从项目 `datasets/weapon-icons/raw` 生成训练样本 |
| 武器图标模型训练 | [train_mobile_mixed.py](weapon_icons/train_mobile_mixed.py) | 读取实拍清单和模板，微调 MobileNet 并导出 TorchScript |
| 武器图标网络结构 | [train_mobile.py](weapon_icons/train_mobile.py) | 定义单通道 MobileNetV3-Small，也可用于模板预训练 |
| 声音模型训练 | [train.py](audio/train.py) | 调用 PUBGAudio 子模块的原生训练入口，沿用其配置、缓存和恢复参数 |

从项目根目录用对应的 Python 环境查看参数：

```powershell
python train/weapon_icons/train_mobile_mixed.py --help
python train/audio/train.py --help
```

当前发布的武器模型使用 `--size 181 70 --threshold 0.75`。全量训练清单与独立地图 OOD 目录位于 `datasets/weapon-icons`。训练输出由命令指定，日常程序从 `release` 启动。

声音网络和损失函数由 [PUBGAudio](../modules/PUBGAudio) 维护。需要冻结数据版本、归档训练源码并导出验证选模结果时，使用模块的 [run_spatial_training.py](../modules/PUBGAudio/tools/run_spatial_training.py)。

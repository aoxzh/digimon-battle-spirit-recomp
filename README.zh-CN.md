# Digimon Battle Spirit Recomp（数码宝贝驯兽师 战斗之魂 · WonderSwan Color 原生移植）

<p align="center"><img src="media/icon.png" width="128" alt="图标"></p>

> **作者 X：[@aoxzh](https://x.com/aoxzh)** · **仓库：** https://github.com/aoxzh/digimon-battle-spirit-recomp

通过 **V30MZ 静态重编译** 将 WonderSwan Color《数码宝贝驯兽师 战斗之魂》做成原生程序，**不是模拟器**。请自备合法卡带 dump **以及** 官方 WonderSwan Color **8 KiB boot ROM**。本仓库不包含、不提供任何游戏文件或 BIOS。

[English](README.md) | 简体中文 | [日本語](README.ja.md)

## 你需要准备

- **游戏：** Japan/Korea (En,Ja) **4 MiB** dump（SHA-1 `757e92177385a14d979227edee1cb544b4c56bd6`）
- **BIOS：** 官方 WSC boot ROM（测试用 MD5 `880893bd5a7d53fff826bd76a83d566e`，仅供自检，勿传播）
- 仅使用你合法获得的备份

## 快速开始

```bash
python3 port/tools/lift.py --rom /path/to/game.wsc --bios /path/to/bios.rom
cmake -S port -B port/build -DCMAKE_BUILD_TYPE=Release && cmake --build port/build -j
./run_macos.sh /path/to/game.wsc /path/to/bios.rom
```

Windows 请使用 `launcher/` 下的首次启动器（会索要 ROM 与 BIOS，并带仓库与 X 链接的 About）。详情见 [docs/BUILDING.md](docs/BUILDING.md)。

## 状态

早期可玩：可进标题与演示；与 MAME 标题静态像素基本一致。演示场景背景渐变等仍有已知差异。完整通关未宣称。

## 法律

独立同人项目，与万代南梦宫、东映动画等无关。源码 MIT；游戏与 BIOS 版权归权利方，本仓库不收录。

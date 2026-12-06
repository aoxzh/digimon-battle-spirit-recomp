# Digimon Battle Spirit Recomp（数码宝贝驯兽师 战斗之魂 · WonderSwan Color 原生移植）

<p align="center"><img src="media/icon.png" width="128" alt="图标"></p>

> **作者 X：[@aoxzh](https://x.com/aoxzh)** · **仓库：** https://github.com/aoxzh/digimon-battle-spirit-recomp

通过 **V30MZ 静态重编译** 将 WonderSwan Color《数码宝贝驯兽师 战斗之魂》做成原生程序，**不是模拟器**。请自备合法卡带 dump **以及** 官方 WonderSwan Color **8 KiB boot ROM**。本仓库不包含、不提供任何游戏文件或 BIOS。

[English](README.md) | 简体中文 | [日本語](README.ja.md)

## 你需要准备

- **游戏：** Japan/Korea (En,Ja) **4 MiB** dump（SHA-1 `757e92177385a14d979227edee1cb544b4c56bd6`）
- **BIOS：** 官方 WSC boot ROM（测试用 MD5 `880893bd5a7d53fff826bd76a83d566e`，仅供自检，勿传播）
- 仅使用你合法获得的备份

## Windows 下载

从 [Releases](https://github.com/aoxzh/digimon-battle-spirit-recomp/releases/latest) 下载 **DigimonBattleSpiritRecomp-win64-0.1.0.zip**，解压到可写目录（不要放在 `Program Files`），运行 **`Digimon Battle Spirit Recomp.exe`**。首次启动会要求选择 4 MiB Japan/Korea `.wsc` 与官方 8 KiB WSC boot ROM，然后在本机编译。压缩包不含游戏、BIOS、存档或已 lift 的游戏 C。未签名 exe 可能触发 SmartScreen，选 *More info → Run anyway*。本机需要 Python 3（`pip install -r requirements.txt`）、CMake ≥ 3.20 和 C++ 编译器。

## 快速开始

```bash
python3 port/tools/lift.py --rom /path/to/game.wsc --bios /path/to/bios.rom
cmake -S port -B port/build -DCMAKE_BUILD_TYPE=Release && cmake --build port/build -j
./run_macos.sh /path/to/game.wsc /path/to/bios.rom
```

Windows 请直接用上面的 Release 压缩包。自行编译启动器见 [docs/BUILDING.md](docs/BUILDING.md)。

## 状态

早期可玩：可进标题与演示；与 MAME 标题静态像素基本一致。演示场景背景渐变等仍有已知差异。完整通关未宣称。

## 法律

独立同人项目，与万代南梦宫、东映动画等无关。源码 MIT；游戏与 BIOS 版权归权利方，本仓库不收录。

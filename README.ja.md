# Digimon Battle Spirit Recomp

<p align="center"><img src="media/icon.png" width="128" alt="icon"></p>

> **X: [@aoxzh](https://x.com/aoxzh)** · **Repository:** https://github.com/aoxzh/digimon-battle-spirit-recomp

WonderSwan Color『デジモンテイマーズ バトルスピリット』の **静的再コンパイル** によるネイティブ移植です。エミュレータではありません。合法に入手した **カートリッジ dump** と公式 **WSC ブート ROM（8 KiB）** が必要です。ゲームデータと BIOS は配布しません。

[English](README.md) | [简体中文](README.zh-CN.md) | 日本語

## 対応 dump（初回）

- Japan/Korea (En,Ja) **4 MiB** — SHA-1 `757e92177385a14d979227edee1cb544b4c56bd6`
- Ver.1.5 (Japan) 8 MiB は後日対応予定

## ビルド

```bash
python3 port/tools/lift.py --rom /path/to/game.wsc --bios /path/to/bios.rom
cmake -S port -B port/build -DCMAKE_BUILD_TYPE=Release && cmake --build port/build -j
./run_macos.sh /path/to/game.wsc /path/to/bios.rom
```

詳細は [docs/BUILDING.md](docs/BUILDING.md)。Windows は `launcher/` の初回起動ランチャーを参照。

## 免責

非公式ファンプロジェクトです。バンダイ・東映などとは無関係。ソースは MIT。ゲームと BIOS の著作権は権利者に帰属し、本リポジトリには含まれません。

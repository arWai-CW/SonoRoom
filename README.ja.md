<div align="center">

# SonoRoom

[English](README.md) | [繁體中文](README.zh-TW.md) | **日本語**

[![Release v2.0.0](https://img.shields.io/badge/release-v2.0.0-6147ad?style=flat-square)](https://github.com/arWai-CW/SonoRoom/releases/tag/v2.0.0)
[![License: GPLv3](https://img.shields.io/badge/license-GPLv3-3ea6ff?style=flat-square)](LICENSE)
[![Platforms](https://img.shields.io/badge/platforms-macOS%20Universal%20%7C%20Windows%20x64%20%7C%20Linux%20Source-2ea67a?style=flat-square)](#ダウンロードとインストールv200)
[![Engine](https://img.shields.io/badge/engine-JUCE%208%20%2B%20Opus%201.6.1-d9a426?style=flat-square)](#オーディオおよびネットワーク基盤)

**60fps ダークコンソールミキサー、VST3 / AU / LV2 プラグインホスト、2系統の共有エフェクトバス、ワンクリック 24-bit ロスレス・マルチトラックステム録音を備えた、低遅延スタンドアロン・オンライン合奏ルーム。**

</div>

SonoRoom は、Jesse Chappell 氏とコントリビューターによる [SonoBus](https://github.com/sonosaurus/sonobus) をベースにしたオープンソース（GPLv3）フォークです。低遅延の AOO ピアツーピア音声エンジンを継承しつつ、SonoRoom 2.0.0 ではセルフホスト対応のオンラインバンド練習に特化したデスクトップアプリへと刷新しました。アカウント登録不要、リンクひとつでの素早い入室、NAT 越えのための自動 UDP リレーフォールバック、長時間でも疲れにくいプロ仕様ミキサー、あらゆる DAW へそのまま読み込めるマルチトラック録音を一つのアプリに統合しています。

![SonoRoom 2.0.0 ダークコンソールミキサーおよび合奏ルーム画面](images/sonoroom-readme-hero.png)

---

## SonoRoom 2.0.0 の主な新機能

- **スタンドアロン・デスクトップ専用設計**：macOS Universal（`arm64` + `x86_64`）および Windows `x64` のネイティブバイナリを提供（Linux はソースビルド対応）。アプリ内で **VST3 / AU / LV2** エフェクトプラグインを直接ホストできます。旧モバイル版や DAW プラグイン出力、旧 UI を整理し、高速で統一感のあるワークスペースを実現しました。
- **60fps 低疲労ダークコンソールミキサー**：
  - 全チャンネルのセクションが綺麗に揃うコンソール設計に、**60fps ステレオ L/R ピークメーター**、LUFS ラウドネスメーター、設定可能な Master Soft Limiter を統合。
  - 各チャンネルに **8スロットの VST3 / AU / LV2 インサートラック** を搭載し、**ドラッグ＆ドロップでのインサートコピー**、**FX チェーンプリセット**、**A/B 比較**、**Undo / Redo**、**Live Smooth フェーダー補間**、プラグイン遅延警告バッジをサポート。
  - ロックフリーな **4系統 VCA グループフェーダー（VCA A–D）** と、マスターストリップ一体型の **個人モニター用ヘッドホン Cue Mix 縦型メーターフェーダー（-60 ～ +6 dB）** を搭載。配信や録音に影響を与えずに手元のモニター音量だけを調整できます。
- **2系統の共有エフェクトバス（Dual Shared Aux）**：
  - **Shared Aux 1（共有リバーブ）**：ルーム内の1人がステレオ VST3 / AU / LV2 リバーブをホストするだけで全員が同じ空間を共有可能。各メンバーは自身のウェット音量と聴取 ON/OFF を調整でき、ホストは全体／メンバー別のプリフェーダー送信を切り替えられます。
  - **Shared Aux 2（共有ディレイ / Glue バス）**：8スロットのインサートラック（ドラッグ＆ドロップ、プリセット、A/B 比較対応）、バス名編集、各チャンネルの水平センドバー、独立した `MON`（モニター）／`STR`（配信）ルーティングを装備。
- **ワンクリック・ロスレス・マルチトラックステム録音**：リアルタイム安全なロックフリー・リングバッファにより、サンプル精度でタイムラインが完全に揃った **24-bit / 16-bit WAV または FLAC** を同時書き出しします（`00_Master`、`01_Self`［Pre-FX / Post-FX 切替可］、最大32名の個別トラック `02_<メンバー名>`、`Aux1_SharedReverb`、`Aux2_SharedAux2`、オプションの `MixMinusSelf`）。録音フォルダを **あらゆる DAW** にドラッグするだけで、手動の位置合わせなしにすぐミックスできます。
- **ルームロック ＆ メンバーバランス・スナップショット**：
  - **Room Lock（ルームロック）**：ホストがワンクリックで入室をロックし、P2P 許可リストにより想定外の参加者をブロック。ホストが退室した場合は自動的にロック解除されます。
  - **Mix Snapshots（ミックス比率スナップショット）**：メンバー名に紐づけて音量・パン・ミュート／ソロ・Aux センド・VCA 割り当て・バス設定を丸ごと保存・呼び出しできます。
- **最新オーディオ基盤（JUCE 8 + Opus 1.6.1）**：
  - **JUCE 8.0.18**：Windows では Direct2D GPU 描画に対応し、HarfBuzz による鮮明な日本語・中国語テキスト表示を実現。
  - **Opus 1.6.1**：用途に応じた2つのセッションモードを切り替え可能。**Low Latency（音楽モード）** では追加遅延ゼロの低遅延経路（16-bit 非圧縮 PCM も選択可）を維持し、**Chat モード** では **Opus DRED + Deep PLC + インバンド FEC** を有効化してパケットロス下でも明瞭な会話を保ちます。
- **日本語・中国語（繁／簡）・英語の完全ローカライズ**：12言語の再起動不要ライブ切替と UI スケーリングに対応。ルーム名変更、ルーム内チャットバブル、半透明ピクチャ・イン・ピクチャ（PiP HUD）、同期メトロノーム、サウンドボード、マイクテスト、さらに仮想ケーブル不要のネイティブ **OBS Direct** 出力を備えています。

---

## ダークルーム合奏画面 ＆ リアルタイム通信診断

演奏に集中したいときは、ダークルーム画面で各メンバーの発音インジケーター、`Direct UDP`／`UDP Relayed` バッジ、遅延・Ping・ジッターのリアルタイムグラフ、コーデック表示、音量調整、共有リバーブ操作を一望できます。画面下部・上部から **コンソールミキサー**、**ルームロック**、**Low Latency / Chat 切替**、**PiP HUD**、**ルームチャット** へ素早くアクセス可能です。

![SonoRoom 2.0.0 ダークルーム参加者カードとリアルタイムネットワーク診断](images/sonoroom-readme-simple-room.png)

---

## 信号経路・2系統共有 Aux・マルチトラック録音パイプライン

音声スレッドでの動的メモリ確保をゼロに抑えたリアルタイム安全設計（RealtimeSanitizer で継続検証）を採用。個人ヘッドホンモニター（Cue Mix）、配信出力（OBS Direct）、マルチトラック録音は完全に分離されているため、手元のモニター調整が配信や録音ステムに影響することはありません。

![SonoRoom 2.0.0 オーディオ信号経路・2系統共有Aux・マルチトラック録音構成図](images/sonoroom-readme-signal-flow.png)

---

## 本家 SonoBus との主な違い

| 項目 | SonoRoom 2.0.0 | 本家 SonoBus |
| --- | --- | --- |
| コンセプト | 低音域の明瞭さとプロ仕様ミキシングを重視したスタンドアロン・オンライン合奏ルーム | デスクトップ・DAW プラグイン・モバイル向けの汎用低遅延オーディオ |
| 入室とサーバー方式 | デフォルトの公開サーバーなし（`host[:port]` を明示指定、既定ポート `10998`）。招待コード・`sonoroom://join/...` リンクにサーバー情報を内包 | 既定の公開接続サーバーあり（カスタムサーバーも可） |
| NAT 越え・リレー | Direct UDP を最優先し、接続不可時は対応サーバー経由の UDP リレーへ自動切替。メンバー個別の手動切替にも対応 | ピアツーピア優先（リレー対応はサーバー構成に依存） |
| エンジン・コーデック | JUCE 8.0.18 + Opus 1.6.1（既定 `128 kbps/ch`）。音楽低遅延モード＋会話向け DRED / Deep PLC、自動セーフレイテンシ調整 | 本家 JUCE / Opus 構成（既定 `96 kbps/ch`）、手動／自動レイテンシ設定 |
| ミキサー＆プラグイン | 60fps ダークコンソール、8スロット VST3/AU/LV2 インサート、D&D コピー、FX プリセット、A/B 比較、Undo/Redo、VCA 4系統、LUFS + Limiter、Cue Mix | クラシックなミキサー＆接続 UI、内蔵ダイナミクス／EQ |
| 共有エフェクト | **2系統の共有 Aux**：Shared Aux 1（全員共有ステレオリバーブ）＋ Shared Aux 2（8スロット共有ディレイ／Glue バス、MON/STR 切替） | 各クライアントのローカル・マスターリバーブのみ |
| 録音＆ルーム管理 | ワンクリック 24-bit WAV/FLAC 同期ステム録音（`Master` / `Self` / `Peers` / `Aux 1・2`）、ホスト **Room Lock**、**ミックス比率スナップショット** | 基本録音のみ（共有 Aux 分離・ルームロック・スナップショットなし） |
| 配信＆多言語対応 | ネイティブ **OBS Direct** 共有メモリプラグイン（macOS/Windows）、日本語／繁體中文／簡體中文／英語の完全対応、即時言語切替、自動アップデート | DAW プラグイン・モバイル版を提供（OBS 専用共有メモリプラグインなし） |

> DAW プラグイン版（VST3/AU/AAX）、モバイルアプリ、または公開 SonoBus サーバーが必要な場合は、本家 [sonobus.net](https://sonobus.net) をご利用ください。

---

## 招待リンク・セルフホストサーバー・ルームロック

アプリ起動時にニックネームと **サーバーアドレス**（例：`connect.example.com` または `connect.example.com:10998`）を入力してルームを作成、または **ロビー** を開きます。ポート番号を省略した場合は `10998` が使用され、入力したアドレスは次回以降も記憶されます。

ルーム作成後、**コードをコピー**（`room:CODE@connect.example.com:10998`）または **リンクをコピー**（`sonoroom://join/CODE@connect.example.com:10998`）で共有してください。参加者はコード貼り付けまたはリンククリックだけで、ネットワーク設定を手入力せずに入室できます。全員が揃ったらホストが **ルームロック** を有効化することで部外者の入室を防げます（ホスト退室時は自動解除）。

![SonoRoom 2.0.0 接続モデル・自動UDPリレーフォールバック・ルームロック図](images/sonoroom-readme-connection.png)

技術ドキュメント：
- [自動オーディオリレー・セーフレイテンシ・`aooserver` 自前構築ガイド](doc/tokyo-relay.md)
- [共有リバーブ（Shared Reverb）ホスト＆リスナー設定](doc/shared-reverb.md)
- [台北–東京 制御 VM ベンチマーク結果と留意点](doc/benchmark-taipei-tokyo.md)

### オーディオおよびネットワークに関する重要事項

- **マイク使用時は必ず有線ヘッドホンを使用してください。** 音楽的な音質を保つため、エコーキャンセルや自動ノイズ抑制は行っていません。
- **有線 LAN（Ethernet）を強く推奨します。** Wi-Fi のジッターやパケットロスはバッファ増大と遅延増加の原因になります。
- **音声ストリームは暗号化されません。** 可能な限りピア間で直接 UDP 通信し、直通できない場合のみ接続サーバーの UDP リレーを経由します。

---

## ダウンロードとインストール（v2.0.0）

ビルド済みバイナリと SHA-256 チェックサムは [GitHub Releases（v2.0.0）](https://github.com/arWai-CW/SonoRoom/releases/tag/v2.0.0) から入手できます。

### Windows（`x64`）

- **`SonoRoom-windows-x64-setup.exe`**（管理者権限不要で Local AppData にインストール、スタートメニューおよびディープリンク登録付き）または **`SonoRoom-windows-x64.zip`**（ポータブル版、`SonoRoom.exe` を直接起動）をダウンロードしてください。
- 現在のリリースはコード署名されていないため、Windows SmartScreen の警告が表示される場合があります。詳細は [CODE_SIGNING.md](CODE_SIGNING.md) を参照してください。
- **オーディオ＆プラグイン**：初回起動時に **ASIO** ドライバーを自動検出し、利用不可の場合は **WASAPI** へフォールバックします。VST3 プラグインは `%CommonProgramFiles%\VST3` および `%LOCALAPPDATA%\Programs\Common\VST3`（`x64`）からスキャンされます。共有エフェクトのプラグインはホスト側のみのインストールで動作します。
- **アップデート**：インストール版および書き込み可能なポータブル版では、ユーザー承認とチェックサム検証を伴うアプリ内アップデートに対応しています（**オーディオ設定**の「更新を自動的に確認します」から無効化可能、常駐サービスなし）。

### macOS（Universal `arm64` + `x86_64`、macOS 10.15 以降）

- [v2.0.0 Releases](https://github.com/arWai-CW/SonoRoom/releases/tag/v2.0.0) から **`SonoRoom-mac.dmg`** または **`SonoRoom-mac.zip`** をダウンロードし、`SonoRoom.app` を `/Applications` へコピーします。
- ビルドはアドホック署名（Apple 公証なし）です。公式 GitHub Releases から取得したコピーに限り、以下の手順で起動してください：
  1. `SonoRoom.app` を一度起動し、警告が表示されたら **完了（Done）** をクリックします。
  2. ターミナルで `SonoRoom.app` の検疫属性のみを解除し、再度起動します：
     ```sh
     xattr -dr com.apple.quarantine "/Applications/SonoRoom.app"
     ```
  3. または **システム設定 → プライバシーとセキュリティ → セキュリティ** から **このまま開く（Open Anyway）** を選択します。
- **プラグインと低音域の明瞭さ**：macOS では **AU** と **VST3** の両方をホストできます。ベースやリズム隊の練習には **48 kHz / 128 samples** を目安に、Hi-Z 入力または DI ボックス経由で接続し、有線ヘッドホンでモニターしてください。

### Linux

現在 Linux 向けビルド済みバイナリは配布していません。[Linux ビルド手順](linux/BUILDING.md) を参照してソースからビルドしてください（**LV2** / **VST3** ホスト、ALSA / JACK 対応）。

---

## OBS Studio へのミックス出力

**オーディオ設定（Audio Settings）** でメイン出力にヘッドホン／オーディオインターフェースを選んだまま、**ストリーム出力（Stream output）** から以下のいずれかを選択します：

### 方法 1：OBS Direct（推奨 — macOS / Windows で仮想ケーブル不要）

Windows 版（`obs-plugin/`）および macOS `.app` バンドルには、ネイティブ OBS Studio ソースプラグイン **SonoRoom Audio** が同梱されています（VB-CABLE や BlackHole は不要）：

1. SonoRoom の **オーディオ設定 → ストリーム出力** で **OBS Direct** を選択します。
2. **OBS プラグインをインストール（Install OBS Plugin）** をクリックします（Windows は `C:\ProgramData\obs-studio\plugins\` への配置時に一度権限確認が出ます。ポータブル版 OBS の場合は **Portable OBS...** で管理者権限なしに配置可能。macOS は `~/Library/Application Support/obs-studio/plugins/` へ直接インストールされます）。
3. OBS Studio を再起動し、「ソース」の **+** から **SonoRoom Audio** を追加します。

ASIO / CoreAudio インターフェースの動作に影響を与えず、共有メモリ経由で 48 kHz ステレオ音声を OBS へ直接送出します。

### 方法 2：仮想オーディオデバイス（全 OS 対応）

- **Windows**：[VB-CABLE](https://vb-audio.com/Cable/) をインストールし、ストリーム出力に **CABLE Input (Windows Audio)** を選択、OBS 側で **CABLE Output** を音声入力キャプチャとして追加します。
- **macOS**：BlackHole 2ch などをインストールし、ストリーム出力および OBS の音声入力として選択します。
- **Linux**：ALSA ループバックデバイス、または 2ch の JACK キャプチャクライアント（OBS JACK Input Client 等）を選択します。

> ハウリングやエコーを防ぐため、OBS 側で該当ソースの音声モニタリングは **オフ** にしてください。

---

## ソースからのビルド

SonoRoom 2.0.0 のビルドには **CMake 3.22 以上** が必要です。JUCE 8.0.18（`deps/juce`）、AOO（`deps/aoo`）、`ff_meters`（`deps/ff_meters`）はリポジトリに同梱されており、**Opus 1.6.1** は CMake `FetchContent` により自動取得・SHA-256 検証されます（オフライン環境では `-DFETCHCONTENT_SOURCE_DIR_OPUS=/path/to/opus-1.6.1` を指定してください）。

### macOS

Xcode と CMake >= 3.22 が必要です：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DUniversalBinary=ON -DSONOROOM_BUILD_TESTS=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

ローカルで単一アーキテクチャ向けに高速ビルドする場合は `-DUniversalBinary=OFF` を指定します。成果物は `build/SonoBus_artefacts/Release/Standalone/SonoRoom.app` に出力されます。

### Windows（Visual Studio 2022）

[Steinberg ASIO SDK 2.3.4](https://download.steinberg.net/sdk_downloads/ASIO-SDK_2.3.4_2025-10-15.zip)（GPLv3 に基づき使用）を展開し、PowerShell で以下を実行します：

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DASIO_SDK_DIR=C:/path/to/ASIOSDK" -DSONOROOM_BUILD_TESTS=ON
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
```

### Linux

[linux/BUILDING.md](linux/BUILDING.md) に沿って依存パッケージを導入した上で CMake ビルドします：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSONOROOM_BUILD_TESTS=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

### 単体テスト ＆ セルフホストサーバー

- JUCE をビルドせずに 20 本のスタンドアロン C++17 単体テスト（`-Wall -Wextra -Werror`）を実行：
  ```sh
  bash scripts/run_room_tests.sh
  ```
- 自前のシグナリング・UDP リレー・共有リバーブサーバーを構築する手順は [ヘッドレス `aooserver` のビルドガイド](doc/tokyo-relay.md#building-the-headless-server) を参照してください。

---

## オーディオおよびネットワーク基盤

- **フレームワーク**：[JUCE 8.0.18](deps/juce)（デスクトップ音声・フォント描画パッチ適用済み）
- **トランスポート**：[AOO (Audio over OSC)](deps/aoo) ＋ SonoRoom 独自拡張（UDP リレー・共有リバーブ・ルームロック）
- **コーデック**：[Opus 1.6.1](https://opus-codec.org/)（Chat モードで DRED + Deep PLC 有効、各アーキテクチャ向け NEON / SSE / AVX2 SIMD 最適化ビルド）
- **リアルタイム安全性**：LLVM RealtimeSanitizer（RTSan）によりランダムなブロックサイズでのオーディオコールバックを継続検証

---

## ライセンス ＆ クレジット

SonoBus は **Jesse Chappell** 氏およびコントリビューターによって開発され、**GPLv3** でライセンスされています。SonoRoom も引き続き **GPLv3** を継承します（[LICENSE](LICENSE) および [LICENSE_EXCEPTION](LICENSE_EXCEPTION) を参照）。

- **アップストリームリポジトリ**：[github.com/sonosaurus/sonobus](https://github.com/sonosaurus/sonobus)
- **AOO ライブラリ**：Christof Ressi
- **Soundboard 機能**：Sten Wessel、Hannah Schellekens
- **ドキュメント・翻訳**：Michael Eskin、Tony Becker、RelationLife（Taewook Yang）ほかコミュニティ貢献者の皆さま

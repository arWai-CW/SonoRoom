<div align="center">

# SonoRoom

[English](README.md) | **繁體中文** | [日本語](README.ja.md)

[![Release v2.0.0](https://img.shields.io/badge/release-v2.0.0-6147ad?style=flat-square)](https://github.com/arWai-CW/SonoRoom/releases/tag/v2.0.0)
[![License: GPLv3](https://img.shields.io/badge/license-GPLv3-3ea6ff?style=flat-square)](LICENSE)
[![Platforms](https://img.shields.io/badge/platforms-macOS%20Universal%20%7C%20Windows%20x64%20%7C%20Linux%20Source-2ea67a?style=flat-square)](#下載與安裝v200)
[![Engine](https://img.shields.io/badge/engine-JUCE%208%20%2B%20Opus%201.6.1-d9a426?style=flat-square)](#音訊與網路核心架構)

**專為線上樂團排練打造的純桌面低延遲夾 Band 房：內建 60fps 深色專業混音台、VST3 / AU / LV2 外掛載入、雙共用效果匯流排，以及一鍵 24-bit 無損多軌分軌錄音。**

</div>

SonoRoom 是基於 Jesse Chappell 與貢獻者所開發之 [SonoBus](https://github.com/sonosaurus/sonobus) 的開源（GPLv3）分支。SonoRoom 2.0.0 保留低延遲 AOO 點對點音訊引擎，並全面重塑為自建伺服器友善的線上排練桌面軟體：免綁公用帳號、一鍵連結入房、NAT 受阻自動 UDP 中繼備援、低疲勞專業混音台，以及排練完可直接拖入任何 DAW 後製的多軌無損分軌錄音。

![SonoRoom 2.0.0 深色專業混音台與排練室介面](images/sonoroom-readme-hero.png)

---

## SonoRoom 2.0.0 核心亮點

- **專注桌面 Standalone 體驗**：提供原生 macOS Universal（`arm64` + `x86_64`）與 Windows `x64` 執行檔（並支援 Linux 原始碼編譯），內建 **VST3 / AU / LV2** 外掛宿主（Host）能力。2.0.0 移除過時行動端目標、DAW 外掛輸出與舊版複雜介面，換取更輕快統一的操作體驗。
- **60fps 低疲勞深色專業混音台**：
  - 統一對齊的通道條設計，具備 **60fps 雙聲道 L/R 峰值錶頭**、LUFS 響度錶與可調式 Master Soft Limiter。
  - 每軌支援 **8 槽 VST3 / AU / LV2 Insert Rack**，完整提供 **拖放複製外掛**、**FX Chain Preset 效果鏈預設**、**A/B 即時對比**、**Undo / Redo**、**Live Smooth 平滑推子** 與外掛延遲警告徽章。
  - 內建 **4 組 VCA 群組推子（VCA A–D）**（無鎖即時安全架構）與整合在 Master 通道內的 **個人耳機 Cue Mix 垂直錶頭推子（-60 至 +6 dB）**，獨立調整個人監聽音量而不影響直播或錄音。
- **雙共用效果匯流排（Dual Shared Aux）**：
  - **Shared Aux 1（共用殘響 Shared Reverb）**：房內僅需一人載入立體聲 VST3 / AU / LV2 殘響外掛，全房共享空間感；每位成員獨立調整濕聲比例與收聽開關，房主支援全域與單一成員 Pre-Fader 發送。
  - **Shared Aux 2（共用延遲 / Glue 匯流排）**：完整 8 槽 Insert Rack（支援拖放、FX Preset、A/B 對比）、自訂匯流排名稱、各軌水平 Send 推條，以及獨立 `MON`（監聽）／`STR`（串流）路由切換。
- **一鍵 24-bit 無損多軌分軌錄音**：採用無鎖即時安全環形緩衝區（Ring Buffer），同步寫出時間軸完全對齊（Sample-accurate）的 **24-bit / 16-bit WAV 或 FLAC** 分軌檔：`00_Master`、`01_Self`（支援 Pre-FX / Post-FX）、每位遠端成員獨立軌 `02_<成員名稱>`（最多 32 人）、`Aux1_SharedReverb`、`Aux2_SharedAux2`，以及選用 `MixMinusSelf`。排練結束後整包拖進 **任何 DAW** 即可直接混音，零手動對軌。
- **房間鎖定與成員比例快照**：
  - **Room Lock（房間鎖定）**：房主可一鍵鎖定房間，透過點對點白名單阻擋未受邀新成員進入；若房主離房則自動解鎖。
  - **Mix Snapshots（成員混音比例快照）**：依成員名稱儲存與還原整組混音設定（各成員音量、聲像、靜音／獨奏、Aux 發送量、VCA 分組與匯流排狀態）。
- **現代化音訊地基（JUCE 8 + Opus 1.6.1）**：
  - **JUCE 8.0.18**：Windows 預設啟用 Direct2D GPU 加速渲染，並透過 HarfBuzz 呈現銳利清晰的中文字與日文字體。
  - **Opus 1.6.1**：提供雙模式即時切換——**低延遲（音樂模式）** 維持零額外延遲路徑（並支援 16-bit 無壓縮 PCM）；**語音聊天模式（Chat Mode）** 啟用 **Opus DRED + Deep PLC + 頻內 FEC**，在丟包網路下仍保持清晰流暢對話。
- **完整繁體中文／簡體中文／日文／英文在地化**：內建 12 語系即時免重啟切換與 UI 縮放，搭配房間重新命名、房內聊天氣泡、半透明子母畫面（PiP HUD）、同步節拍器、Soundboard 音效板、麥克風測試，以及原生 **OBS Direct** 零虛擬線材串流。

---

## 深色排練室介面與即時網路診斷

排練中需要簡潔視野時，深色排練室畫面將每位團員的發聲指示、`Direct UDP`／`UDP Relayed` 連線徽章、即時延遲／Ping／抖動曲線圖、編碼資訊、音量控制與共用殘響列整合於同一個視窗；下方與頂部可一鍵切換 **混音台**、**房間鎖定**、**低延遲／語音模式**、**PiP 懸浮窗** 與 **房內聊天**。

![SonoRoom 2.0.0 深色排練室成員卡片與即時網路診斷](images/sonoroom-readme-simple-room.png)

---

## 音訊訊號流、雙共用匯流排與多軌錄音架構

所有通道與錄音緩衝皆通過 RealtimeSanitizer（RTSan）驗證，音訊執行緒零動態記憶體配置。個人耳機監聽（Cue Mix）、直播串流輸出（OBS Direct）與無損多軌分軌錄音三條路徑彼此獨立，調整耳機音量絕不干擾直播或分軌檔案。

![SonoRoom 2.0.0 音訊訊號流、雙共用匯流排與多軌分軌錄音架構圖](images/sonoroom-readme-signal-flow.png)

---

## SonoRoom 與上游 SonoBus 的差異

| 項目 | SonoRoom 2.0.0 | 上游 SonoBus |
| --- | --- | --- |
| 產品定位 | 純桌面線上樂團排練與遠距合奏，兼顧低頻清晰度與專業混音工作流 | 涵蓋桌面、DAW 外掛與行動裝置的通用低延遲音訊工具 |
| 入房與伺服器模型 | 不預設公用伺服器，手動輸入 `host[:port]`（預設埠 `10998`）；房號與 `sonoroom://join/...` 連結內含伺服器位址 | 預設連至官方公用連線伺服器，可選自訂伺服器 |
| NAT 穿透與中繼 | 優先直連 UDP，遇嚴格 NAT 時自動切換至相容伺服器的 UDP 中繼，並可針對個別成員手動切換直連／中繼 | 優先點對點直連，中繼視伺服器部署而定 |
| 音訊引擎與編碼 | JUCE 8.0.18 + Opus 1.6.1（預設 `128 kbps/ch`）；音樂零額外延遲模式 + 語音 DRED / Deep PLC 模式；自動安全延遲與自適應抖動緩衝 | 上游 JUCE / Opus 架構（預設 `96 kbps/ch`）與手動／自動延遲控制 |
| 混音台與外掛宿主 | 內建 60fps 深色混音台、8 槽 VST3/AU/LV2 Insert、拖放複製、FX Preset、A/B 對比、Undo/Redo、4 組 VCA、LUFS + Limiter、耳機 Cue Mix | 傳統混音與連線畫面，內建基本動態／EQ |
| 共用效果匯流排 | **雙共用 Aux**：Shared Aux 1（全房共用立體聲殘響）＋ Shared Aux 2（8 槽共用延遲／Glue 匯流排，獨立 MON/STR 路由） | 僅各端本機主殘響 |
| 錄音與房間管理 | 一鍵 24-bit WAV/FLAC 對齊分軌錄音（`Master`、`Self`、`Peers`、`Aux 1/2`）、房主 **Room Lock** 與 **成員比例快照** | 基礎錄音，無共用匯流排分軌、房間鎖定或比例快照 |
| 串流與在地化 | 原生 **OBS Direct** 共享記憶體串流外掛（macOS/Windows）、完整繁中／簡中／日文／英文介面、即時切語系、UI 縮放與自動更新 | 涵蓋 DAW 外掛與行動版；無專屬 OBS 共享記憶體外掛 |

> 若你需要 DAW 外掛格式（VST3/AU/AAX）、手機版 App 或官方公用伺服器，請使用上游 [sonobus.net](https://sonobus.net)。

---

## 邀請連結、自建伺服器與房間鎖定

在桌面版輸入暱稱與 **伺服器位址**（例如 `connect.example.com` 或 `connect.example.com:10998`）即可建立房間或瀏覽 **大廳**。SonoRoom 會記住你輸入的位址，省略埠號時預設使用 `10998`。本軟體不綁定任何預設公用伺服器。

建立房間後，點擊 **複製房號**（`room:CODE@connect.example.com:10998`）或 **複製連結**（`sonoroom://join/CODE@connect.example.com:10998`）。受邀團員貼上房號或直接點擊連結即可入房，不需手動輸入任何網路設定。全員到齊後，房主可點擊 **鎖定房間** 阻擋陌生人進入；若房主離房，系統會自動解鎖。

![SonoRoom 2.0.0 連線架構、自動 UDP 中繼備援與房間鎖定示意圖](images/sonoroom-readme-connection.png)

深入技術文件：
- [自動音訊中繼、安全延遲與自建 `aooserver` 指南](doc/tokyo-relay.md)
- [共用殘響（Shared Reverb）設定說明](doc/shared-reverb.md)
- [台北–東京受控虛擬機網路基準測試與限制說明](doc/benchmark-taipei-tokyo.md)

### 重要音訊與網路須知

- **使用麥克風時務必配戴有線耳機**：SonoRoom 刻意不套用回音消除或自動降噪，以完整保留樂器音色與動態。
- **強烈建議使用有線網路（Ethernet）**：Wi-Fi 的抖動與封包遺失會迫使緩衝區加大、增加延遲。
- **音訊串流未加密**：音訊會優先於成員間點對點傳輸，僅在直連失敗時透過自建伺服器的 UDP 中繼轉送。

---

## 下載與安裝（v2.0.0）

正式桌面發行檔與 SHA-256 校驗碼皆發布於 [GitHub Releases（v2.0.0）](https://github.com/arWai-CW/SonoRoom/releases/tag/v2.0.0)。

### Windows（`x64`）

- 下載 **`SonoRoom-windows-x64-setup.exe`**（安裝至目前使用者的 Local AppData，建立開始功能表捷徑並註冊深層連結，無需系統管理員權限）或 **`SonoRoom-windows-x64.zip`**（免安裝攜帶版，直接執行 `SonoRoom.exe`）。
- 目前發行檔尚未進行 Authenticode 簽章，Windows 可能顯示未知發行者警告；詳細簽章狀態與驗證方式請見 [CODE_SIGNING.md](CODE_SIGNING.md)。
- **音訊裝置與外掛**：首次啟動優先嘗試已安裝的 **ASIO** 驅動，無可用裝置時自動退回 **WASAPI**。VST3 外掛會自動掃描 `%CommonProgramFiles%\VST3` 與 `%LOCALAPPDATA%\Programs\Common\VST3`（`x64`）。共用效果僅需由主辦人安裝該外掛即可。
- **軟體更新**：安裝版與可寫入的攜帶版皆支援經使用者同意並通過校驗碼驗證的原地自動更新（可在 **音訊設定** 中關閉「自動檢查更新」，無常駐背景服務）。

### macOS（Universal `arm64` + `x86_64`，macOS 10.15 以上）

- 從 [v2.0.0 Releases](https://github.com/arWai-CW/SonoRoom/releases/tag/v2.0.0) 下載 **`SonoRoom-mac.dmg`** 或 **`SonoRoom-mac.zip`**，將 `SonoRoom.app` 拖曳至「應用程式」資料夾。
- 目前為 Ad-hoc 簽章且未經 Apple 公證。確認檔案來自官方 GitHub Releases 後，請依以下步驟開啟：
  1. 從「應用程式」開啟 `SonoRoom.app`，若跳出阻擋提示請點選 **完成（Done）**。
  2. 開啟「終端機」僅移除 `SonoRoom.app` 的隔離屬性後重新開啟：
     ```sh
     xattr -dr com.apple.quarantine "/Applications/SonoRoom.app"
     ```
  3. 或前往 **系統設定 → 隱私權與安全性 → 安全性**，點選 **強制打開（Open Anyway）**。
- **外掛與低頻清晰度建議**：macOS 同時支援載入 **AU** 與 **VST3** 外掛。排練貝斯與節奏組建議從 **48 kHz / 128 samples** 開始，樂器接入介面 Hi-Z 孔或 DI Box，並使用有線耳機監聽。

### Linux

目前不提供預編譯 Linux 執行檔，請參考 [Linux 編譯說明](linux/BUILDING.md) 自行編譯（支援載入 **LV2** 與 **VST3** 外掛，以及 ALSA / JACK）。

---

## 串流混音至 OBS Studio

在 **音訊設定（Audio Settings）** 中保留你的耳機或錄音介面作為主要輸出，並於 **串流輸出（Stream output）** 選擇下列任一方案：

### 方案一：OBS Direct（推薦 — macOS 與 Windows 免裝虛擬音訊線材）

Windows 發行包（`obs-plugin/`）與 macOS `.app` 均內建原生 **SonoRoom Audio** OBS 來源外掛，無需安裝 VB-CABLE 或 BlackHole：

1. 在 SonoRoom **音訊設定 → 串流輸出** 選擇 **OBS Direct**。
2. 點擊 **安裝 OBS 外掛（Install OBS Plugin）**（Windows 會提示一次權限以複製至 `C:\ProgramData\obs-studio\plugins\`，攜帶版 OBS 可點選 **Portable OBS...** 免管理員權限安裝；macOS 直接安裝至 `~/Library/Application Support/obs-studio/plugins/`）。
3. 重新啟動 OBS Studio，在「來源」點擊 **+** 並加入 **SonoRoom Audio**。

SonoRoom 會透過共享記憶體將 48 kHz 立體聲直接送往 OBS，完全不影響你原本的 ASIO / CoreAudio 監聽裝置。

### 方案二：虛擬音訊裝置（全平台適用）

- **Windows**：安裝 [VB-CABLE](https://vb-audio.com/Cable/)，於串流輸出選擇 **CABLE Input (Windows Audio)**，並在 OBS 新增音訊輸入擷取 **CABLE Output**。
- **macOS**：安裝 BlackHole 2ch，於串流輸出選擇該裝置並在 OBS 擷取。
- **Linux**：選擇 ALSA loopback 裝置或雙聲道 JACK 擷取端（例如 OBS JACK Input Client）。

> 請將 OBS 內該來源的監聽（Monitoring）設為 **關閉**，避免產生回音或迴授。

---

## 從原始碼編譯

SonoRoom 2.0.0 使用 **CMake 3.22+**。JUCE 8.0.18（`deps/juce`）、AOO（`deps/aoo`）與 `ff_meters`（`deps/ff_meters`）均已收錄於本儲存庫；**Opus 1.6.1** 會由 CMake `FetchContent` 自動下載並進行 SHA-256 校驗（離線編譯可加上 `-DFETCHCONTENT_SOURCE_DIR_OPUS=/path/to/opus-1.6.1`）。

### macOS

需安裝 Xcode 與 CMake >= 3.22：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DUniversalBinary=ON -DSONOROOM_BUILD_TESTS=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

本機快速單架構編譯可改用 `-DUniversalBinary=OFF`。完成後的執行檔位於 `build/SonoBus_artefacts/Release/Standalone/SonoRoom.app`。

### Windows（Visual Studio 2022）

下載並解壓縮 [Steinberg ASIO SDK 2.3.4](https://download.steinberg.net/sdk_downloads/ASIO-SDK_2.3.4_2025-10-15.zip)（依 GPLv3 使用），於 PowerShell 執行：

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DASIO_SDK_DIR=C:/path/to/ASIOSDK" -DSONOROOM_BUILD_TESTS=ON
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
```

### Linux

請參考 [linux/BUILDING.md](linux/BUILDING.md) 安裝系統相依套件，或直接使用 CMake 建置：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSONOROOM_BUILD_TESTS=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

### 單元測試與自建伺服器

- 不需編譯 JUCE 即可快速執行 20 項獨立 C++17 單元測試（`-Wall -Wextra -Werror`）：
  ```sh
  bash scripts/run_room_tests.sh
  ```
- 若要部署自用信令、UDP 中繼與共用殘響伺服器，請參考 [建置 Headless `aooserver` 指南](doc/tokyo-relay.md#building-the-headless-server)。

---

## 音訊與網路核心架構

- **介面與音訊框架**：[JUCE 8.0.18](deps/juce)（內含桌面音訊與字體修正）
- **網路音訊傳輸**：[AOO (Audio over OSC)](deps/aoo)，整合 SonoRoom UDP 中繼、共用殘響與房間鎖定擴充
- **音訊編碼**：[Opus 1.6.1](https://opus-codec.org/)（語音模式啟用 DRED + Deep PLC；音樂模式維持原聲低延遲與原生 NEON / SSE / AVX2 SIMD 加速）
- **即時執行緒安全**：透過 LLVM RealtimeSanitizer（RTSan）於隨機區塊大小下持續驗證零音訊執行緒配置

---

## 授權與致謝

SonoBus 由 **Jesse Chappell** 與貢獻者開發並以 **GPLv3** 授權；SonoRoom 維持 **GPLv3** 授權（詳見 [LICENSE](LICENSE) 與 [LICENSE_EXCEPTION](LICENSE_EXCEPTION)）。

- **上游專案**：[github.com/sonosaurus/sonobus](https://github.com/sonosaurus/sonobus)
- **AOO 函式庫**：Christof Ressi
- **Soundboard 功能**：Sten Wessel、Hannah Schellekens
- **文件與多語翻譯**：Michael Eskin、Tony Becker、RelationLife（Taewook Yang）及社群貢獻者

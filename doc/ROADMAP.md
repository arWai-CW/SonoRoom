# SonoRoom 路線圖 (Roadmap)

**核心產品定位**：比 SYNCROOM 更開放可控、自帶 Studio One 級混音台與第三方 VST3/AU 空間感的純 Standalone 低延遲線上夾 Band 房。

- **對標 SYNCROOM**：低延遲排練、簡單直覺的房間體驗；但免綁特定帳號、支援自建伺服器、原生支援第三方 VST3/AU（Shared Reverb + Per-Peer/Master Insert Rack）與 OBS 串流。
- **對標 Studio One**：深色低疲勞 Console 視覺、拖放式 Insert 鏈、精準錶頭與 LUFS、Undo/Redo 與 Preset 工作流。

---

## Phase 1：地基現代化（已完成）

- [x] 移除舊版 SonoBus Advanced UI（38 個舊 UI 檔案）與根目錄死碼 `JUCE/`（6.0.8，3,068 檔）。
- [x] 升級框架至 **JUCE 8.0.18-security**（Windows 預設 Direct2D GPU 渲染、HarfBuzz 跨平台字體、移植必要 ALSA / CoreAudio / FreeType patch）。
- [x] 升級 **Opus 1.6.1**（跨平台 CMake `FetchContent`），僅於 **Chat Mode** 啟用 DRED / Deep PLC 丟包恢復，**Music Mode** 維持零額外開銷低延遲路徑。
- [x] 移除 DAW Plugin 輸出目標（VST3 / AU / LV2 / `SonoBusInst`），專注 **Standalone**（保留 VST3 / AU / LV2 **Host** 能力）。
- [x] 雙視角 Code Review（Helium + DeepSeek）並修補所有 P0 / P1 / P2 問題（Windows MSVC `/MT`、RTSan 全 8 單元插樁、Opus Universal Binary 分架構 `lipo` SIMD、DRED 預配置零熱區 heap、per-endpoint `sockaddr_storage` + `sendto()`、macOS Deep Link 異步排隊、PendingPeer 即時刷新）。

## Phase 2：架構重構與工程穩定度（已完成主要目標）

- [x] 將 12,706 行 `SonobusPluginProcessor.cpp` 拆分為 8 個職責模組（Core / Audio / Network / Peers / PeerControls / OscChat / State / Media），並清理 `SonobusPluginProcessorInternal.h`。
- [x] 將 3 個大型 header-only Mixer 檔（`RoomMixerView`、`RoomMixerControls`、`RoomMixerInsertRack`）拆分為 `.h` / `.cpp`。
- [x] 清理 73 個零引用舊 `SBData` 圖檔。
- [x] 驗證 CTest 28/28、`run_room_tests.sh` 20/20、`llvm@22` RealtimeSanitizer（10,000 次隨機 block size）全數通過。
- [ ] （可選・低優）按需清理 `mobile/` 與舊 `release/` 廢棄腳本；暫不硬改 `juce_add_gui_app`，維持目前穩定的 Standalone 打包與 CI 目標路徑。

## Phase 3：排練與後製閉環（聚焦高價值項目）

- [ ] **P3-3（高優・核心賣點）**：一鍵多軌無損分軌錄音（每個成員獨立 WAV stem + Master 混音 + 自動對齊時間軸），排練完可直接拖入 Studio One 混音，零手動對軌。
- [ ] **P3-1（補齊小缺口）**：房主已記憶 Shared Reverb & Insert，後續視需求補齊房間鎖定與成員比例快照。
- [x] ~~P3-2（多點 Relay）~~：降優先，專注維護日台雙向穩定。
- [x] ~~P3-4（大流量加密公用中繼）~~：不列入計畫（配合 OCI Free Tier 自用定位）。

## Phase 4：Studio One 級 Console 手感與 60fps 儀表（下一步）

- [ ] **P4-3**：藉 JUCE 8（Windows Direct2D GPU + 原生 `VBlankAttachment`）將分散的 20Hz / 30Hz Mixer & Room Meter 升級為統一 **60fps**（dirty-rect 局部重繪，降低 UI CPU 佔用）。
- [ ] **P4-1（規劃中）**：DAW 級 Console 效率（成員軌之間拖放複製 Insert / FX Chain Preset、A/B 對比、VCA / 群組推子、獨立 Cue Mix 個人監聽偏好）。
- [ ] **P4-2（規劃中）**：多組 Shared Aux Send（例如 Room Reverb + Delay / Glue Bus），全房共用聲學空間。

# CI Runner 評估報告：GitHub Standard Hosted vs Blacksmith vs Depot

本文件根據 SonoRoom 近 30 天（`2026-11-29` 至 `2026-12-29`）的實際 GitHub Actions 遙測數據，比較 GitHub Standard Hosted、Blacksmith 與 Depot 三種 Runner 方案，並說明如何透過 Repository Variables 以零侵入、預設不啟用（opt-in）的方式切換 Runner。

## 1. 30 天 CI 遙測基準（2026-11-29 ~ 2026-12-29）

- 總計：**579 個 workflow runs**、**1,242 個 jobs**
- 實際機器時間：**120.32 小時**（7,219.2 分鐘）
- GitHub 計費時間（單一 job 無條件進位至整分鐘）：**128.72 小時**（7,723 分鐘）
- 整分鐘進位浪費：**503.8 分鐘**（約 8.40 小時，佔實際機器時間約 7.0%）

| 平台 | Runner 標籤 | Job 數 / 平均耗時 | 實際機器時間 | 機器時間佔比 | 計費分鐘數 |
| --- | --- | --- | ---: | ---: | ---: |
| **macOS（合計）** | `macos-15-intel` + `macos-latest` | 467 jobs | **88.98h** | **74.0%** | **5,572 min** |
| ├ macOS Intel | `macos-15-intel` | 106 jobs，平均 `1,399s`（23.3m） | 41.19h | 34.2% | — |
| └ macOS ARM64 | `macos-latest` | 361 jobs，平均 `476.5s`（7.9m） | 47.78h | 39.7% | — |
| **Windows** | `windows-2022` | — | **25.81h** | **21.5%** | **1,750 min** |
| **Linux** | `ubuntu-24.04` | — | **5.53h** | **4.6%** | **401 min** |
| **總計** | — | **1,242 jobs** | **120.32h** | **100%** | **7,723 min** |

關鍵觀察：

1. macOS 佔總機器時間 **74.0%**。其中 `macos-15-intel` 的單次平均耗時（23.3 分鐘）接近 `macos-latest` ARM64（7.9 分鐘）的 **2.94 倍**。
2. Windows 佔 **21.5%**。經實測 `windows-2025` 發生嚴重退化且 CTest 失敗（見下方第 4 節），故預設維持 `windows-2022`，並保留 `CI_WINDOWS_RUNNER` 供後續驗證或 opt-in 切換。
3. Linux（RTSan 與 `clang-format`）僅佔 **4.6%**，總計 401 分鐘。

## 2. Public vs Private 成本基準區分

| 平台 | 2026 GitHub 標準費率（Private） | 30 天計費分鐘 | Private 等值金額 | 佔 Private 總額 | Public Repo 實付（`arWai-CW/SonoRoom`） |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS | `$0.062 / min` | 5,572 min | **$345.46** | **94.5%** | **$0** |
| Windows | `$0.010 / min` | 1,750 min | **$17.50** | 4.8% | **$0** |
| Linux | `$0.006 / min` | 401 min | **$2.41** | 0.7% | **$0** |
| **合計** | — | **7,723 min** | **~$365.37 / 30d** | **100%** | **$0** |

> **重點**：`arWai-CW/SonoRoom` 目前為 **Public repository**，使用 GitHub-hosted 標準 Runner 實付為 **$0**。`~$365.37 / 30d` 是以 Private 等值標準費率換算的基準值（其中 macOS 單獨佔 **$345.46 = 94.5%**），僅作為評估第三方付費 Runner 或未來若轉 Private 時的成本參考。

## 3. Runner 方案比較：GitHub Standard Hosted vs Blacksmith vs Depot

| 比較項目 | GitHub Standard Hosted | Blacksmith | Depot |
| --- | --- | --- | --- |
| **計費模式** | Public 免費；Private 按分鐘計費 | 按量計費（pay-as-you-go），無月租底費 | 訂閱制（月費 `$20` / `$200` 起） |
| **計費粒度** | 每個 job 無條件進位至整分鐘（近 30 天浪費 **503.8 min**） | **按秒計費（per-second billing）**，消除進位浪費 | 依方案而定 |
| **免費額度** | Public 標準 Runner 無限免費 | 每月 **3,000 分鐘免費** 2-vCPU Linux（足夠覆蓋 SonoRoom 目前 ~401 min 的 Linux 用量） | 無對應原生免費 CI 額度 |
| **macOS 規格與費率** | Intel / ARM64 標準 VM（Private `$0.062/min`） | 實體 **Apple M4**：6-vCPU **`$0.08/min`**、12-vCPU **`$0.16/min`** | 非主力場景 |
| **Windows 支援** | 原生支援（`windows-2025` / `windows-2022`） | 支援（視專案選配標籤） | 非主力場景 |
| **核心優勢與適配度** | 零設定、零第三方 App 依賴；預設 `windows-2022` 穩定可靠 | 適合純原生 C++/CMake 建置；Apple M4 建置 macOS universal binary 預估 **2x–3x 加速**，Linux RTSan 預估 **~2x 加速**（公開參考案例：`pingdotgg/t3code`） | 主打 Docker / BuildKit 層快取與容器建置；對 SonoRoom 純原生 C++/CMake macOS + Windows 工作負載**適配度低** |
| **SonoRoom Public Repo 成本** | **$0 / 30d** | Linux 可落在 3,000 分鐘免費額度內；macOS M4 為付費項目（`$0.08–$0.16/min`，除非另獲 OSS 額度） | 需固定月費 `$20–$200+` |
| **Private 等值經濟性** | `~$365.37 / 30d` | 若 macOS 加速 2x–3x 且按秒計費：6-vCPU M4 約 `$142–$214/30d`，12-vCPU M4 約 `$285–$427/30d`（相較 `$345.46` 具競爭力且明顯更快） | 不具優勢 |

## 4. 結論與建議

1. **預設維持 GitHub Standard Hosted + 保留 `windows-2022`**：
   - 對 Public repo 而言維持 **$0** 成本，且無需安裝任何第三方 GitHub App 即可正常執行（fork 或未授權 repo 皆不會中斷）。
   - **實測結論（`windows-2025` 退回）**：在真實 CI（run `#52548074744`，job `162582897999`）測試 `windows-2025` 時，耗時退化至 **`977s`（16.3 分鐘）** 且在 **CTest** 階段失敗；相較之下，原基準 `windows-2022` 約 7 分鐘出頭且通過完整測試。因此本 PR 將預設 Windows Runner 退回 `windows-2022`（`SCCACHE_GHA_VERSION` 同步隔離），仍保留 `CI_WINDOWS_RUNNER` 供未來映像檔改善後再次測試或 opt-in。
2. **不採用 Depot**：
   - SonoRoom 的 CI 瓶頸在原生 macOS C++/CMake（74.0%）與 Windows MSVC（21.5%），Depot 的 Docker/BuildKit 快取優勢無法兌現，且有固定月費門檻。
3. **Blacksmith 採 opt-in 備案**：
   - 本 PR 已將所有 workflow 的 `runs-on` 參數化，透過 Repository Variables 即可一鍵切換，無須再改 workflow YAML。
   - 若未來需要極致 PR turnaround 或 repo 轉為 Private，優先測試 `CI_MACOS_RUNNER`（Apple M4）與 `CI_LINUX_RUNNER`（`blacksmith-4vcpu-ubuntu-2404`）。

## 5. Opt-in 啟用指南（3 步驟）

目前已參數化的 Repository Variables（皆為選填，未設定時自動退回 GitHub 預設 Runner）：

| 變數名稱 | 影響的 Workflow / Job | 未設定時的預設值 | Blacksmith 範例值 |
| --- | --- | --- | --- |
| `CI_MACOS_RUNNER` | `macos.yml` (`build` 與 `package-mac-universal`，同時用於 `build` ccache key) | `macos-15` | `blacksmith-12vcpu-macos-26` 或 `blacksmith-6vcpu-macos-15` |
| `CI_MACOS_X64_RUNNER` | `macos.yml` (`build-macos-x64`，同時用於 ccache key) | `macos-15-intel` | 自訂 x86_64 macOS 標籤 |
| `CI_WINDOWS_RUNNER` | `macos.yml` (`windows`，同時用於 `SCCACHE_GHA_VERSION`) | `windows-2022` | 自訂或 Blacksmith 對應 Windows 標籤（`windows-2025` 實測退化至 16.3m 且 CTest 失敗，不建議預設啟用） |
| `CI_LINUX_RUNNER` | `macos.yml` (`unit-tests`、`release`)、`realtime-sanitizer.yml` (`realtime-sanitizer`)、`lint.yml` (`clang-format`)、`sanitizers.yml` (`asan-ubsan`、`tsan`、`thread-safety-and-formal`) | `ubuntu-latest` / `ubuntu-24.04` | `blacksmith-4vcpu-ubuntu-2404` |

> 注意：`macos.yml` 的 `workflow_dispatch` 若手動觸發，輸入欄位 `inputs.macos_runner` 優先權高於 `vars.CI_MACOS_RUNNER`（`pull_request` 與 `push` 觸發時 `inputs.macos_runner` 為空，會直接套用 `vars.CI_MACOS_RUNNER`）。

### 啟用步驟

1. **安裝 Runner App**：在 GitHub repo 或 organization 安裝 [Blacksmith](https://www.blacksmith.sh/) GitHub App，並確認計費或免費額度設定。
2. **設定 Repository Variables**：前往 **Settings → Secrets and variables → Actions → Variables**，新增需要的變數：
   - `CI_MACOS_RUNNER` = `blacksmith-12vcpu-macos-26`（或 `blacksmith-6vcpu-macos-15`）
   - `CI_LINUX_RUNNER` = `blacksmith-4vcpu-ubuntu-2404`
   - （選填）`CI_WINDOWS_RUNNER` = 目標 Windows Runner 標籤
3. **驗證與回退**：
   - 開啟或重跑任意 PR，確認各 job 的 `runs-on` 與快取 key（macOS ccache key、Windows `SCCACHE_GHA_VERSION`）皆已隔離為對應 Runner 標籤。
   - 若要立即回退，只需**刪除**對應的 Repository Variable，下一次 workflow 執行即自動回到 GitHub Standard Hosted 預設值，無需 revert commit。

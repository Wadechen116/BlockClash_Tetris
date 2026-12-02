# 原創介面圖示集 v1

52 個 SVG，對應原生 Qt Quick 介面的操作、模式、狀態與遊戲幣。
圖示只表達形狀，不包含字母、數字、文字字型、地區貨幣符號或手勢。
遊戲方塊是幾何形狀；`coin` 為無字樣的雙層圓形幣緣。

- 路徑：`assets/icons/<name>.svg`，名稱固定為小寫 `snake_case`。
- 畫布：`viewBox="0 0 24 24"`，透明背景，圖形保持 1:1。
- 線條：主要外框 1.75，圓端點／圓接角；實心音符、圓點及暫停條提供小尺寸辨識。
- 顏色：來源黑色，QML 依 **alpha** 著色；不依賴 SVG `currentColor` 繼承。
- 介面圖示使用 24 logical px 起；16 px 只供縮圖檢查，觸控命中區沿用既有大按鈕。
- SVG `<title>` 是開發描述，不是 UI 翻譯來源；tooltip、長按說明、`Accessible.name` 由 QML 語系資源提供。
- 暫停／繼續、音效開／關、軟降／硬降等狀態靠幾何區分，不只改顏色。
- 數字、剩餘時間、價格、確認對象及風險說明仍應保留可讀文字；圖示不取代必要確認內容。

檔案清單與 SHA-256：[manifest.json](manifest.json)。來源及授權狀態：[LICENSES.md](LICENSES.md)。
Qt 原生渲染預覽：[contact-sheet.png](preview/contact-sheet.png)。

## 導覽與操作

| name | 用途／對應操作 |
|---|---|
| `pause` | 暫停目前本機對局 |
| `resume` | 從暫停恢復遊戲 |
| `exit` | 離開／投降入口；保留原本確認流程 |
| `retry` | 結果頁同模式重玩 |
| `home` | 回主選單 |
| `menu` | 開啟功能選單 |
| `back` | 返回上一頁 |
| `settings` | 開啟設定；滑桿形狀 |
| `shop` | 商城／購物入口 |
| `confirm` | 確認；仍搭配翻譯後動作名稱 |
| `cancel` | 取消目前對話框 |
| `tutorial` | 新手教學／操作指南 |
| `info` | 資訊說明 |
| `help` | 求助／操作提示 |
| `warning` | 需注意的狀態；搭配具體原因 |
| `lock` | 尚未解鎖／不可用的功能 |

## 遊戲輸入

圖示不改按鍵綁定或 input bits；接線沿用 `KeyInput`。

| name | 用途 | 現行 input bit |
|---|---|---|
| `hold` | 暫存方塊；方塊與托盤 | 128 |
| `rotate_cw` | 順時針旋轉；圓箭頭與中心方塊 | 16 |
| `rotate_ccw` | 逆時針旋轉；與 CW 鏡像 | 32 |
| `rotate_180` | 旋轉半圈；兩端箭頭與中心方塊 | 64 |
| `move_left` | 左移 | 1 |
| `move_right` | 右移 | 2 |
| `soft_drop` | 軟降；單一向下箭頭 | 4 |
| `hard_drop` | 硬降；雙重向下箭頭及落地線；保留防誤觸 | 8 |

`retry` 沒有中心方塊，避免與旋轉輸入混淆。

## 聲音、觸覺與語言

| name | 用途／對應操作 |
|---|---|
| `sound_on` | 主聲音啟用 |
| `sound_off` | 主聲音靜音；波形改為叉號 |
| `music_on` | 背景音樂啟用 |
| `music_off` | 背景音樂關閉；音符加斜線 |
| `sfx` | 遊戲音效音量／設定 |
| `vibration` | 觸覺回饋啟用 |
| `vibration_off` | 觸覺回饋關閉；手機加斜線 |
| `language` | 系統／手動語系設定；無文字地球形狀 |

## 數值與結果

| name | 用途／對應顯示 |
|---|---|
| `coin` | 遊戲幣餘額或價格；數值另外以 locale 格式顯示 |
| `trophy` | 勝利／獎盃 |
| `pb` | 個人最佳紀錄；獎章形狀，不含 PB 字母 |
| `timer` | 經過時間／剩餘時間 |
| `lines` | 消行數 |
| `level` | 等級；逐級上升的階梯 |
| `score` | 分數 |
| `next` | 下一個方塊預覽 |
| `combo` | 連擊；相扣的鏈節 |

## 模式

模式選擇保留翻譯後名稱或首次說明，尤其是網路對戰與直接連線的差異。

| name | 用途／對應模式 |
|---|---|
| `mode_solo` | 單人自由遊玩 |
| `mode_cpu` | 與電腦對戰 |
| `mode_online` | 系統配對的網路對戰 |
| `mode_team` | 群組／隊伍對戰 |
| `mode_p2p` | 點對點直接連線 |
| `mode_sprint` | 40 行衝刺；終點旗 |
| `mode_ultra` | 限時得分挑戰；沙漏 |
| `mode_challenge` | 通用挑戰入口；登頂旗 |

## 商城道具

這些是介面圖示，**不新增道具規則、SKU 或效果**，也不取代既有 `EffectIcon` 的戰鬥呈現。

| name | 既有 SKU | 意義 |
|---|---|---|
| `item_haste` | `item_haste` | 加快下落速度 |
| `item_slow` | `item_slow` | 減慢下落速度 |
| `item_obscure` | `item_obscure` | 隱藏下一個方塊預覽 |

## 接線與檢查

只把根目錄 `*.svg` 加入客戶端資源，勿將 `tools/` 或 `preview/` 納入遊戲資源。
新增檔案後若資源清單由 CMake configure 產生，請重新 configure。

```sh
python3 assets/icons/tools/build_icons.py
```

Windows 已安裝本專案 Qt 6.5.1 時，執行 `tools/preview.cmd`，會在專案
`build-codex-icons` 建置獨立 QtSvg 預覽工具，將結果輸出到 `preview/`。
工具檢查 SVG 可解析、24 格 viewBox、實際筆畫邊界、16／24／32 px 非空渲染，
以及容易混淆控制的像素形狀是否不同。`preview/validation.json` 保存結果。

這是來源圖示的 QtSvg 渲染檢查；QML alpha-mask 著色、實際頁面排版、八語系說明、
觸控與螢幕閱讀器接線，仍由客戶端整合檢查確認。

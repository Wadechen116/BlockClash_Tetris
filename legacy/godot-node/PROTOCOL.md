# Tetris 原型協定 v1

此文件是各代理的共同實作契約。Node.js ESM，Godot 4.x GDScript；WebSocket JSON 文字封包，預設 ws://127.0.0.1:8080/ws。

## Client → Server

- `{"type":"hello","name":"Player","token":""}`：空 token 建立訪客；有效 token 恢復。
- `{"type":"start","mode":"solo"}` 或 mode `cpu`。
- `{"type":"queue","teamSize":1}`：整數 1–5；相同人數的佇列滿 2N 人開局。
- `{"type":"cancel"}`：取消配對。
- `{"type":"leave"}`：離開對局（視為棄權）。
- `{"type":"input","action":"left"}`：left/right/down/rotate/drop/hold。
- `{"type":"create_room"}`：建立邀請碼 1v1 私人房。
- `{"type":"join_room","code":"ABC123"}`：加入私人房；這是伺服器中繼，並非 P2P。
- `{"type":"shop"}`：取得錢包／商店。
- `{"type":"buy","sku":"theme_ocean","requestId":"unique-per-purchase"}`：購買；requestId 是冪等鍵。

## Server → Client

- `welcome`: `{type,playerId,token,profile,catalog}`。
- `profile`: `{type,profile,catalog}`，profile `{id,name,coins,inventory:[{sku,quantity}]}`，catalog `[{sku,name,price,kind}]`。
- `queued`: `{type,teamSize,waiting,required}`。
- `room_created`: `{type,code}`。
- `state`: `{type,roomId,mode,status,winner,players}`；status playing/finished，winner team 整數或 null。players 是 `{id,name,team,board,piece,ghost,next,hold,score,lines,level,over}` 陣列。
- `error`: `{type,code,message}`；`left`: `{type}`；`cancelled`: `{type}`。

棋盤 board 是 20 列 × 10 欄整數陣列，0 空格，1–7 方塊色，8 垃圾行。piece 為 null 或 `{type,color,cells:[[x,y],...]}`，座標皆為絕對棋盤座標；ghost 為 `[[x,y],...]`。next 是方塊名稱陣列，hold 為名稱或 null。所有規則由伺服器決定。商店第一版僅外觀，避免付費戰力。

## Engine API（Server/src/engine.js）

具名匯出 `Game`。`new Game(seed=number)`；`.input(action)`、`.tick()`、`.cpuStep()` 回傳 `{lines,attack}`（無事件時 0）；`.addGarbage(count)`；`.snapshot()` 回傳上述棋盤欄位。`.over` 可讀寫以供棄權；`.score`、`.lines` 可讀。tick 呼叫頻率由 level 決定，非每個網路 tick 呼叫。七袋隨機；basic wall kicks，非官方完整 SRS；CPU 啟發式落點搜尋。

## 範圍界線

原型先集中式運行；離線模式、真正 P2P（signaling + ICE/STUN/TURN）、固定隊伍邀請、排名、正式帳號、金流、跨平台打包均追蹤於後續里程碑，不可宣稱已完成。

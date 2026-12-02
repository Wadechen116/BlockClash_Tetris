import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BlockClash

Item {
    id: shop
    objectName: "shop"
    Component.onCompleted: { if (!net.connected) net.connectToServer(); else net.requestShop() }
    property var errors: ({})   // sku -> message
    Connections {
        target: net
        function onPurchaseSucceeded(pid) { toast.show(qsTr("購買成功")); fx.play("clear") }
        function onPurchaseFailed(sku, msg) { const e = Object.assign({}, shop.errors); e[sku] = msg; shop.errors = e }
    }
    readonly property var rulesBySku: { const m = {}; for (const r of net.catalogRules) m[r.sku] = r; return m }
    function ruleOf(sku) { return rulesBySku[sku] }
    // localized item text (C++ CatalogText fallback: UI language -> en -> zh-TW -> legacy). Dialogs keep a copy of
    // the item, so they look the current entry up by sku: a language switch updates them immediately.
    readonly property var catalogBySku: { const m = {}; for (const c of net.catalog) m[c.sku] = c; return m }
    function live(it) { return it ? (catalogBySku[it.sku] || it) : null }
    function nameOf(it) { const c = live(it); return c ? (c.localizedName || c.name || c.sku) : "" }
    function descOf(it) { const c = live(it); return c ? (c.localizedDescription !== undefined ? c.localizedDescription : (c.description || "")) : "" }
    function secs(frames) { return Number(frames / 60).toLocaleString(Qt.locale(), "f", frames % 60 === 0 ? 0 : 1) }
    function targetName(t) { return t === "self" ? qsTr("自己") : t === "ally" ? qsTr("隊友") : (t === "enemy" || t === "opponent") ? qsTr("對手") : t }
    function ruleText(r) {
        const parts = [Theme.effectDescription(r.kind)]
        if (r.durationFrames > 0) parts.push(qsTr("持續 %1 秒").arg(secs(r.durationFrames)))
        if (r.cooldownFrames > 0) parts.push(qsTr("冷卻 %1 秒").arg(secs(r.cooldownFrames)))
        if (r.target) parts.push(qsTr("對象：%1").arg(targetName(r.target)))
        return parts.filter(p => !!p).join(qsTr("・"))
    }
    function kindName(k) { return k === "theme" ? qsTr("主題") : k === "skin" ? qsTr("方塊外觀") : k === "effect" ? qsTr("特效") : k === "item" ? qsTr("對戰道具") : k }
    function kindColor(k) { return k === "item" ? Theme.neon2 : k === "theme" ? Theme.neon : k === "skin" ? Theme.good : Theme.accent }
    function qtyOf(sku) { for (const i of (net.profile.inventory || [])) if (i.sku === sku) return i.qty; return 0 }

    Rectangle { anchors.fill: parent; color: Theme.bg }

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 16; spacing: 12
        RowLayout {
            Layout.fillWidth: true
            IconButton { iconName: "back"; fallback: "‹"; tip: qsTr("返回"); glow: Theme.textDim; implicitWidth: 44; implicitHeight: 40; onClicked: stack.pop() }
            Text { text: qsTr("商店"); color: Theme.accent; font.pixelSize: 30; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
            Rectangle {
                visible: net.loggedIn
                radius: 18; color: Theme.card; border.color: Theme.accent; implicitHeight: 36; implicitWidth: walletRow.implicitWidth + 24
                Layout.maximumWidth: shop.width * 0.6
                // wallet: coin icon + amount (name in the tooltip / accessible name), gems keep their translated label
                Row {
                    id: walletRow; anchors.centerIn: parent; spacing: 6
                    Accessible.role: Accessible.StaticText
                    Accessible.name: qsTr("%1 %2　寶石 %3").arg(net.currencyName).arg(net.profile.coins).arg(net.profile.gems)
                    Icon { name: "coin"; fallback: "¤"; color: Theme.accent; width: 24; height: 24; anchors.verticalCenter: parent.verticalCenter }
                    Text { text: Number(net.profile.coins || 0).toLocaleString(Qt.locale(), "f", 0); color: Theme.text; font.pixelSize: 15; anchors.verticalCenter: parent.verticalCenter }
                    Text { text: "  " + qsTr("寶石 %1").arg(Number(net.profile.gems || 0).toLocaleString(Qt.locale(), "f", 0)); color: Theme.text; font.pixelSize: 15; anchors.verticalCenter: parent.verticalCenter }
                }
            }
        }
        Text { visible: !net.loggedIn; text: qsTr("商店需要連線並登入伺服器才能購買（%1）").arg(net.status); color: Theme.textDim; wrapMode: Text.Wrap; Layout.fillWidth: true }
        Text { text: net.walletInfoText; color: Theme.textDim; font.pixelSize: 12; wrapMode: Text.Wrap; Layout.fillWidth: true }

        GridView {
            id: grid
            Layout.fillWidth: true; Layout.fillHeight: true; clip: true
            readonly property int cols: Math.max(1, Math.floor(width / 230))
            cellWidth: width / cols; cellHeight: 248   // rules (<=3 lines) + localized description (<=2 lines) + button; th/ru run long
            model: net.catalog
            delegate: Item {
                required property var modelData
                width: grid.cellWidth; height: grid.cellHeight
                readonly property int qty: shop.qtyOf(modelData.sku)
                readonly property bool owned: qty > 0
                readonly property bool equippable: modelData.kind === "theme" || modelData.kind === "skin"
                readonly property bool equipped: (modelData.kind === "theme" && net.profile.theme === modelData.sku) || (modelData.kind === "skin" && net.profile.skin === modelData.sku)
                readonly property bool pending: net.pendingSkus.indexOf(modelData.sku) >= 0
                readonly property string err: shop.errors[modelData.sku] || ""
                readonly property bool affordable: modelData.currency === "gems" ? net.profile.gems >= modelData.price : net.profile.coins >= modelData.price
                Rectangle {
                    anchors.fill: parent; anchors.margins: 6; radius: Theme.radius
                    color: Theme.card; border.width: 2
                    border.color: err ? Theme.danger : equipped ? Theme.good : Theme.cardBorder
                    Rectangle { width: parent.width; height: 6; radius: 3; color: shop.kindColor(modelData.kind) }
                    ColumnLayout {
                        anchors.fill: parent; anchors.margins: 12; anchors.topMargin: 16; spacing: 4
                        RowLayout {
                            spacing: 8
                            Rectangle {
                                width: 32; height: 32; radius: 8; color: "#d00a0f2a"
                                border.color: Theme.effectColor(Theme.iconFor(modelData.iconId || modelData.kind)); border.width: 1
                                EffectIcon { anchors.centerIn: parent; width: 22; height: 22; kind: Theme.iconFor(modelData.iconId || modelData.kind) }
                            }
                            Text { text: shop.kindName(modelData.kind); color: shop.kindColor(modelData.kind); font.pixelSize: 12 }
                            Item { Layout.fillWidth: true }
                            Text { visible: owned; text: modelData.stackable ? qsTr("持有 %1").arg(qty) : qsTr("已擁有"); color: Theme.good; font.pixelSize: 12 }
                        }
                        Text { text: shop.nameOf(modelData); color: Theme.text; font.pixelSize: 17; font.bold: true; fontSizeMode: Text.HorizontalFit; minimumPixelSize: 9; Layout.fillWidth: true }
                        Text {
                            text: modelData.currency === "gems" ? qsTr("%1 寶石").arg(modelData.price) : qsTr("%1 %2").arg(modelData.price).arg(net.currencyName)
                            color: affordable ? Theme.accent : Theme.textDim; font.pixelSize: 14
                        }
                        // effect details come from shop_catalog.rules numbers + translated templates (never backend prose)
                        Text {
                            readonly property var rule: shop.ruleOf(modelData.sku)
                            visible: !!rule
                            text: rule ? shop.ruleText(rule) : ""
                            color: Theme.text; font.pixelSize: 12; wrapMode: Text.Wrap; Layout.fillWidth: true
                            id: ruleLine; maximumLineCount: 3; elide: Text.ElideRight
                        }
                        Text {
                            id: descText
                            visible: !!shop.descOf(modelData); text: shop.descOf(modelData); color: Theme.textDim; font.pixelSize: 12
                            wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight; Layout.fillWidth: true
                        }
                        Text {   // long descriptions (th / vi / ru run long): open the full text in the detail sheet
                            visible: descText.truncated || ruleLine.truncated
                            text: qsTr("更多…"); color: Theme.neon; font.pixelSize: 12; font.underline: true
                            MouseArea { anchors.fill: parent; anchors.margins: -6; cursorShape: Qt.PointingHandCursor; onClicked: detail.item = modelData }
                        }
                        Text { visible: !!err; text: err; color: Theme.danger; font.pixelSize: 12; wrapMode: Text.Wrap; Layout.fillWidth: true }
                        Item { Layout.fillHeight: true }
                        RowLayout {
                            Layout.fillWidth: true
                            NeonButton {
                                Layout.fillWidth: true; implicitHeight: 36; font.pixelSize: 14
                                visible: !owned || modelData.stackable
                                text: pending ? qsTr("處理中…") : (net.loggedIn && !affordable) ? qsTr("%1不足").arg(modelData.currency === "gems" ? qsTr("寶石") : net.currencyName) : qsTr("購買")
                                glow: Theme.accent
                                enabled: net.loggedIn && !pending   // unaffordable is shown in the label; the server stays the authority
                                onClicked: { const e = Object.assign({}, shop.errors); delete e[modelData.sku]; shop.errors = e; confirm.ask(modelData) }
                            }
                            NeonButton {
                                Layout.fillWidth: true; implicitHeight: 36; font.pixelSize: 14
                                visible: owned && equippable
                                text: equipped ? qsTr("已裝備") : qsTr("裝備"); enabled: net.loggedIn && !equipped
                                onClicked: net.equip(modelData.kind, modelData.sku)
                            }
                        }
                    }
                }
            }
            Column {
                anchors.centerIn: parent; spacing: 10
                visible: grid.count === 0
                BusyIndicator { anchors.horizontalCenter: parent.horizontalCenter; running: net.catalogLoading; visible: running }
                Text {
                    text: net.catalogLoading ? qsTr("目錄載入中…") : net.loggedIn ? qsTr("目前沒有商品") : qsTr("連線後可瀏覽商品")
                    color: Theme.textDim; font.pixelSize: 15
                }
            }
        }
        RowLayout {
            IconButton { iconName: "retry"; fallback: "↻"; tip: qsTr("重新整理"); enabled: net.loggedIn && !net.catalogLoading; onClicked: net.requestShop(); Layout.fillWidth: true; implicitHeight: 50 }
            IconButton { iconName: "back"; fallback: "‹"; tip: qsTr("返回"); glow: Theme.textDim; onClicked: stack.pop(); Layout.fillWidth: true; implicitHeight: 50 }
        }
    }

    // item detail sheet: full (untruncated) rule details + description
    Rectangle {
        id: detail
        property var item: null
        visible: item !== null; anchors.fill: parent; color: "#c0000000"; z: 5
        MouseArea { anchors.fill: parent; onClicked: detail.item = null }
        Rectangle {
            anchors.centerIn: parent; width: Math.min(parent.width - 40, 440); height: Math.min(parent.height - 60, dc.implicitHeight + 40)
            radius: Theme.radius; color: Theme.panel; border.color: Theme.neon; border.width: 2
            MouseArea { anchors.fill: parent }
            Flickable {
                anchors.fill: parent; anchors.margins: 20; contentHeight: dc.implicitHeight; clip: true
                ColumnLayout {
                    id: dc; width: parent.width; spacing: 10
                    Text { text: shop.nameOf(detail.item); color: Theme.text; font.pixelSize: 20; font.bold: true; wrapMode: Text.Wrap; Layout.fillWidth: true }
                    Text {
                        readonly property var rule: detail.item ? shop.ruleOf(detail.item.sku) : null
                        visible: !!rule; text: rule ? shop.ruleText(rule) : ""; color: Theme.text; font.pixelSize: 14; wrapMode: Text.Wrap; Layout.fillWidth: true
                    }
                    Text { text: shop.descOf(detail.item); visible: text !== ""; color: Theme.textDim; font.pixelSize: 14; wrapMode: Text.Wrap; Layout.fillWidth: true }
                    IconButton { iconName: "back"; fallback: "‹"; tip: qsTr("返回"); glow: Theme.textDim; Layout.fillWidth: true; implicitHeight: 46; onClicked: detail.item = null }
                }
            }
        }
    }

    // purchase confirmation
    Rectangle {
        id: confirm
        property var item: null
        function ask(it) { item = it; visible = true }
        visible: false; anchors.fill: parent; color: "#c0000000"
        MouseArea { anchors.fill: parent; onClicked: confirm.visible = false }
        Rectangle {
            anchors.centerIn: parent; width: Math.min(parent.width - 40, 380); height: cc.implicitHeight + 40
            radius: Theme.radius; color: Theme.panel; border.color: Theme.accent; border.width: 2
            MouseArea { anchors.fill: parent }
            ColumnLayout {
                id: cc; anchors.fill: parent; anchors.margins: 20; spacing: 12
                Text { text: qsTr("確認購買"); color: Theme.accent; font.pixelSize: 22; font.bold: true }
                Text {
                    Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text; font.pixelSize: 16
                    text: confirm.item ? (confirm.item.currency === "gems" ? qsTr("以 %2 寶石購買「%1」？").arg(shop.nameOf(confirm.item)).arg(confirm.item.price) : qsTr("以 %2 %3購買「%1」？").arg(shop.nameOf(confirm.item)).arg(confirm.item.price).arg(net.currencyName)) : ""
                }
                RowLayout {
                    IconButton { iconName: "cancel"; fallback: "✕"; showText: true; tip: qsTr("取消"); glow: Theme.textDim; Layout.fillWidth: true; implicitHeight: 50; onClicked: confirm.visible = false }
                    IconButton { iconName: "confirm"; fallback: "✓"; showText: true; tip: qsTr("購買"); glow: Theme.accent; Layout.fillWidth: true; implicitHeight: 50; onClicked: { net.buy(confirm.item.sku, 1); confirm.visible = false } }
                }
            }
        }
    }
}

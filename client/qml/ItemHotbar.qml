import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import BlockClash

// Combat item hotbar. P2P / demo: slots from the core (uses, cooldown) via game.itemSlots.
// Online: owned inventory entries whose catalog kind is "item"; effects come from server `effect` events.
Item {
    id: bar
    property real cell: 20
    implicitHeight: Math.max(54, cell * 2.8)
    readonly property bool coreDriven: game.itemSlots.length > 0
    readonly property var slots: {
        if (coreDriven) return game.itemSlots.slice(0, 7)
        const kinds = {}
        for (const c of net.catalog) kinds[c.sku] = c
        const out = []
        for (const it of (net.profile.inventory || []))
            if (kinds[it.sku] && kinds[it.sku].kind === "item" && out.length < 4)
                out.push({ slot: out.length, sku: it.sku, name: kinds[it.sku].localizedName || kinds[it.sku].name, kind: it.sku.split(".").pop(), usesLeft: it.qty, cooldown: 0, cooldownMax: 0, ready: it.qty > 0, queued: false })
        return out
    }
    // icon: catalog presentation.iconId (by sku) through the asset registry; generic fallback; core kind if no sku
    readonly property var catalogBySku: { const m = {}; for (const c of net.catalog) m[c.sku] = c; return m }
    function iconOf(it) {
        if (!it) return ""
        const c = it.sku ? catalogBySku[it.sku] : undefined
        if (c && c.iconId) return Theme.iconFor(c.iconId)
        return it.sku && c ? "asset_item" : it.kind
    }
    property var pendingUntil: ({})
    property real now: Date.now()
    Timer { interval: 100; repeat: true; running: bar.visible && !bar.coreDriven; onTriggered: bar.now = Date.now() }

    function use(index) {
        if (index >= slots.length) return
        const s = slots[index]
        if (!s.ready) { audio.play("ui.error"); return }
        if (!coreDriven && (pendingUntil[index] || 0) > now) return
        if (game.useItem(s.slot, "")) {
            if (!coreDriven) { const p = Object.assign({}, pendingUntil); p[index] = Date.now() + 2000; pendingUntil = p }
            audio.play("ui.confirm")
        } else audio.play("ui.error")
    }

    RowLayout {
        anchors.fill: parent; spacing: 8
        Repeater {
            model: bar.slots.length > 0 ? bar.slots.length : 4
            delegate: Item {
                id: slotItem
                required property int index
                readonly property var item: index < bar.slots.length ? bar.slots[index] : null
                property bool showHelp: false
                // localized catalog name (NetClient CatalogText fallback) when the sku is in the catalog; else the effect label
                readonly property string itemName: !item ? qsTr("空") : (item.sku && bar.catalogBySku[item.sku] && bar.catalogBySku[item.sku].localizedName) || Theme.effectLabel(item.kind)
                readonly property color kc: item ? Theme.effectColor(item.kind) : Theme.cardBorder
                readonly property real cdFrac: item && item.cooldownMax > 0 ? item.cooldown / item.cooldownMax
                                            : (!bar.coreDriven && (bar.pendingUntil[index] || 0) > bar.now ? ((bar.pendingUntil[index] - bar.now) / 2000) : 0)
                Layout.fillWidth: true; Layout.fillHeight: true
                Layout.maximumWidth: bar.height * 1.25; Layout.preferredWidth: bar.height * 1.25
                Accessible.role: Accessible.Button
                Accessible.name: itemName + (item ? qsTr("，剩餘 %1 次").arg(item.usesLeft) : "")
                Accessible.onPressAction: bar.use(index)
                scale: ma.pressed ? 0.94 : 1
                Behavior on scale { NumberAnimation { duration: Theme.fast } }
                Rectangle {   // ready glow
                    anchors.fill: parent; anchors.margins: -3; radius: 12; color: "transparent"
                    border.color: slotItem.kc; border.width: 2
                    visible: !!slotItem.item && slotItem.item.ready
                    SequentialAnimation on opacity { running: parent.visible && !Theme.reducedMotion; loops: Animation.Infinite
                        NumberAnimation { from: 0.25; to: 0.9; duration: 900; easing.type: Easing.InOutSine }
                        NumberAnimation { from: 0.9; to: 0.25; duration: 900; easing.type: Easing.InOutSine } }
                }
                Rectangle {
                    anchors.fill: parent; radius: 10
                    gradient: Gradient {
                        GradientStop { position: 0; color: slotItem.item ? Qt.rgba(slotItem.kc.r, slotItem.kc.g, slotItem.kc.b, 0.30) : "#0a0f2a" }
                        GradientStop { position: 1; color: "#0c1235" }
                    }
                    border.color: slotItem.item && slotItem.item.queued ? Theme.accent : slotItem.kc; border.width: 1.5
                    opacity: slotItem.item && slotItem.item.usesLeft > 0 ? 1 : 0.4
                }
                Canvas {   // cooldown sweep
                    anchors.fill: parent; anchors.margins: 2
                    property real frac: slotItem.cdFrac
                    onFracChanged: requestPaint()
                    onPaint: {
                        const ctx = getContext("2d"); ctx.reset()
                        if (frac <= 0) return
                        const cx = width / 2, cy = height / 2, r = Math.hypot(width, height)
                        ctx.fillStyle = "rgba(0,0,0,0.6)"
                        ctx.beginPath(); ctx.moveTo(cx, cy)
                        ctx.arc(cx, cy, r, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * frac, false)
                        ctx.closePath(); ctx.fill()
                    }
                }
                Text { x: 6; y: 3; text: slotItem.index + 1; color: "#b8c4e6"; font.pixelSize: 11; font.bold: true }
                Column {
                    anchors.centerIn: parent; width: parent.width - 6; spacing: 2
                    EffectIcon {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.min(slotItem.width * 0.65, slotItem.height * 0.46, 30); height: width
                        kind: bar.iconOf(slotItem.item)
                        color: slotItem.item ? slotItem.kc : Theme.textDim
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: parent.width; horizontalAlignment: Text.AlignHCenter
                        text: slotItem.item ? (slotItem.width >= 54 ? slotItem.itemName + " " : "") + "×" + slotItem.item.usesLeft : qsTr("空")
                        elide: Text.ElideRight
                        color: slotItem.item ? Theme.text : Theme.textDim; font.pixelSize: 12; font.bold: true
                    }
                }
                MouseArea {
                    id: ma; anchors.fill: parent; hoverEnabled: true
                    onPressed: slotItem.showHelp = false
                    onPressAndHold: slotItem.showHelp = true
                    onClicked: if (!slotItem.showHelp) bar.use(slotItem.index)
                    onReleased: helpReset.restart()
                    onCanceled: slotItem.showHelp = false
                }
                Timer { id: helpReset; interval: 100; onTriggered: slotItem.showHelp = false }
                ToolTip.visible: (ma.containsMouse || slotItem.showHelp) && !!slotItem.item
                ToolTip.delay: 400
                ToolTip.text: slotItem.item ? qsTr("%1：%2（按鍵 %3）").arg(Theme.effectLabel(slotItem.item.kind)).arg(Theme.effectDescription(slotItem.item.kind)).arg(slotItem.index + 1) : ""
            }
        }
    }
}

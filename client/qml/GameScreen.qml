import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Particles
import BlockClash

FocusScope {
    id: screen
    objectName: "game"
    focus: true
    Component.onCompleted: forceActiveFocus()
    StackView.onActivated: forceActiveFocus()

    readonly property bool portrait: win.portrait
    readonly property bool online: game.mode === GameSession.Online
    readonly property bool teamView: online || game.mode === GameSession.Demo
    readonly property var allies: game.opponents.filter(p => teamView && p.team === game.myTeam)
    readonly property var enemies: game.opponents.filter(p => !(teamView && p.team === game.myTeam))
    readonly property int oppCount: game.opponents.length
    readonly property bool showHotbar: online || game.itemSlots.length > 0
    // mobile single player: tighter chrome so the well gets more of the screen
    readonly property bool mobileSolo: win.mobile && oppCount === 0
    readonly property real pad: mobileSolo ? 6 : 12
    // landscape phone solo: touch pads sit beside the well instead of under it
    readonly property bool splitTouch: mobileSolo && win.showTouch && !portrait
    readonly property real touchH: splitTouch ? 0 : win.showTouch ? (mobileSolo ? Math.min(height * 0.18, 170) : Math.min(height * 0.22, 200)) : 0
    readonly property real topH: mobileSolo ? 44 : 52
    readonly property real hotbarH: showHotbar ? Math.min(70, Math.max(54, height * 0.06)) : 0
    readonly property bool duel: !portrait && oppCount === 1
    readonly property real oppW: (!portrait && oppCount > 1) ? Math.min(width * (oppCount > 2 ? 0.42 : 0.3), 760) : 0
    readonly property real oppH: (portrait && oppCount > 0) ? Math.min(height * (oppCount > 5 ? 0.34 : oppCount > 3 ? 0.22 : 0.2), 560) : 0
    readonly property real coreW: width - oppW - pad * 2
    readonly property real coreH: height - topH - touchH - oppH - hotbarH - pad * 2
    // duel: hold | board | next  +  opponent at 60% scale, composed and centered as one group
    // known casters of my CURRENTLY ACTIVE effects: kind -> [distinct caster names] (from itemCast only).
    // This is not server targeting telemetry: it never claims who is "aiming" at me.
    // Pruned when an effect expires, cleared on every new game / replay.
    property var sourceOf: ({})
    function pruneSources() {
        const m = {}
        for (const k of game.me.effects) if (sourceOf[k]) m[k] = sourceOf[k]
        sourceOf = m
    }
    function sourceText(k) { return sourceOf[k] ? sourceOf[k].join(qsTr("、")) : "" }
    readonly property var sourceNames: {
        const names = {}
        for (const k of game.me.effects) for (const n of (sourceOf[k] || [])) names[n] = true
        return Object.keys(names)
    }
    readonly property int threatCount: sourceNames.length
    readonly property int threatSeconds: {
        let m = 0
        for (let i = 0; i < game.me.effects.length; ++i) if (sourceOf[game.me.effects[i]]) m = Math.max(m, game.me.effectSeconds[i] || 0)
        return m
    }
    Connections { target: game.me; function onFxChanged() { screen.pruneSources() } }
    Connections { target: game; function onRunningChanged() { if (game.running) screen.sourceOf = ({}) } }
    // y (in well coords) for an overlay of height h that keeps clear of the active piece
    function freeY(h) {
        const H = cell * 20, t = game.me.activeTop, b = game.me.activeBottom
        if (t < 0) return (H - h) * 0.35
        const top = (19 - t) * cell, bot = (20 - b) * cell
        return top >= H - bot ? Math.max(0, (top - h) / 2) : Math.min(H - h, bot + (H - bot - h) / 2)
    }
    function nameOfView(v) { return v === -1 ? qsTr("你") : (game.opponents[v] ? game.opponents[v].name : "") }
    // side columns (hold/stats, next) in cells: narrower on portrait so the well gets the width
    // portrait solo: hold / stats / next move to a slim strip above the well so the well gets the full width
    readonly property bool portraitSolo: portrait && oppCount === 0
    readonly property real stripK: 2.4                  // strip height in cells
    readonly property real stripH: portraitSolo ? cell * stripK : 0
    readonly property real sideK: portraitSolo ? 0 : portrait ? 2.8 : mobileSolo ? 3.8 : 4.6
    readonly property real coreCells: portraitSolo ? 10 + 0.55 + 0.45 + 0.4 : sideK * 2 + 10 + 0.55 + 1.8 + 0.4
    readonly property real cell: Math.max(6, portraitSolo ? Math.min(coreH / (20.4 + stripK), coreW / coreCells)
                                                     : Math.min(coreH / 20.6, coreW / (duel ? coreCells + 1.4 + 6.4 : coreCells)))
    readonly property real duelGap: cell * 1.4
    readonly property real duelMiniW: duel ? cell * 0.6 * 10 + 6 : 0

    Keys.onPressed: (e) => {
        if (e.key === Qt.Key_Escape || e.key === Qt.Key_P) { game.togglePause(); e.accepted = true; return }
        if (e.key === Qt.Key_F3) { win.perfVisible = !win.perfVisible; e.accepted = true; return }
        if (showHotbar && e.key >= Qt.Key_1 && e.key <= Qt.Key_7 && !e.isAutoRepeat) { hotbar.use(e.key - Qt.Key_1); e.accepted = true; return }
        if (keys.keyPressed(e.key, e.isAutoRepeat)) e.accepted = true
    }
    Keys.onReleased: (e) => { if (keys.keyReleased(e.key, e.isAutoRepeat)) e.accepted = true }
    onActiveFocusChanged: if (!activeFocus) keys.clear()

    // ---------------- top bar ----------------
    GlassPanel {
        id: bar; width: parent.width; height: screen.topH; radius: 0; elevation: 1
        RowLayout {
            anchors.fill: parent; anchors.leftMargin: 16; anchors.rightMargin: 10; spacing: 14
            Text { text: game.modeLabel; color: Theme.neon; font.pixelSize: screen.portrait ? 15 : 19; font.bold: true
                   elide: Text.ElideRight; Layout.maximumWidth: Math.max(60, screen.width * (screen.portrait ? 0.3 : 0.25)) }
            Text {
                readonly property int secs: game.goal === GameSession.GoalUltra ? Math.max(0, 120 - game.elapsedSeconds) : game.elapsedSeconds
                text: Math.floor(secs / 60) + ":" + ("0" + secs % 60).slice(-2)
                color: game.goal === GameSession.GoalUltra && secs <= 10 ? Theme.danger : Theme.text; font.pixelSize: screen.portrait ? 14 : 17; font.bold: true
            }
            Row {   // sprint: lines left = lines icon + number (no words, reads the same in every language)
                visible: game.goal === GameSession.GoalSprint; spacing: 4
                Accessible.role: Accessible.StaticText
                Accessible.name: qsTr("剩餘 %1 行").arg(Math.max(0, 40 - game.me.lines))
                Icon { name: "lines"; fallback: "≡"; color: Theme.accent; width: 24; height: width; anchors.verticalCenter: parent.verticalCenter }
                Text { text: Math.max(0, 40 - game.me.lines); color: Theme.accent; font.pixelSize: screen.portrait ? 14 : 17; font.bold: true }
            }
            Rectangle {
                visible: game.authoritative
                radius: 11; color: "#3a2a10"; implicitWidth: authText.implicitWidth + 18; implicitHeight: 24
                Text { id: authText; anchors.centerIn: parent; text: qsTr("伺服器同步模式"); color: Theme.accent; font.pixelSize: 12 }
            }
            Rectangle {
                visible: game.me.danger && game.running
                radius: 11; color: "#4a0a18"; implicitWidth: dangerText.implicitWidth + 18; implicitHeight: 24
                Text { id: dangerText; anchors.centerIn: parent; text: qsTr("危險"); color: Theme.danger; font.pixelSize: 12; font.bold: true }
                SequentialAnimation on opacity { running: parent.visible && !Theme.reducedMotion; loops: Animation.Infinite
                    NumberAnimation { to: 0.4; duration: 380 } NumberAnimation { to: 1; duration: 380 } }
            }
            Item { Layout.fillWidth: true }
            IconButton {
                implicitHeight: 36; implicitWidth: 44
                iconName: game.paused ? "resume" : "pause"; fallback: game.paused ? "▶" : "II"
                tip: game.paused ? qsTr("繼續") : qsTr("暫停"); visible: game.mode === GameSession.Solo || game.mode === GameSession.VsCpu
                onClicked: { game.togglePause(); screen.forceActiveFocus() }
            }
            IconButton {
                implicitHeight: 36; implicitWidth: 44; glow: Theme.danger
                iconName: "exit"; fallback: "✕"
                tip: screen.online || game.mode === GameSession.P2P ? qsTr("投降") : qsTr("離開")
                onClicked: { if (game.running) leaveConfirm.open(); else win.goMenu() }
            }
        }
    }

    // ---------------- opponents ----------------
    Item {
        id: oppArea
        visible: oppCount > 0
        x: portrait ? 8 : screen.duel ? shaker.x + shaker.width + screen.duelGap : parent.width - screen.oppW - 12
        y: screen.duel ? shaker.y + well.y - Math.max(18, screen.cell * 0.9) - 4 : screen.topH + 12
        width: portrait ? parent.width - 16 : screen.duel ? screen.duelMiniW : screen.oppW
        height: portrait ? screen.oppH : parent.height - screen.topH - screen.touchH - 24
        readonly property int nE: screen.enemies.length
        readonly property int nA: screen.allies.length
        readonly property int eCols: nE <= 1 ? 1 : (nE <= 4 ? 2 : (nE <= 6 ? 3 : 3))
        readonly property int pRows: Math.ceil(Math.max(1, nE + nA) / 5)
        readonly property int aCols: Math.max(1, Math.min(4, nA))
        readonly property int eRows: Math.ceil(nE / eCols)
        readonly property int aRows: Math.ceil(nA / aCols)
        // MiniBoard has fixed minimum name/score heights. A cell multiplier alone
        // underestimates short boards and pushes teammates outside the viewport.
        function fitHeight(available) {
            let lo = 0, hi = Math.max(0, available / 20)
            for (let i = 0; i < 20; ++i) {
                const c = (lo + hi) / 2
                const h = Math.max(18, c * 1.5) + 4 + c * 20 + 6 + Math.max(18, c * 1.6)
                if (h <= available) lo = c; else hi = c
            }
            return lo
        }
        function fitWidth(cols, gap) { return Math.max(0, (width - (cols - 1) * gap - cols * 6) / (cols * 10)) }
        readonly property real desktopCell: {
            const rows = Math.max(1, eRows + aRows)
            const labels = (enemyTitle.visible ? enemyTitle.implicitHeight : 0) + (allyTitle.visible ? allyTitle.implicitHeight : 0)
            const sections = (nE > 0 ? 1 : 0) + (nA > 0 ? 1 : 0) + (enemyTitle.visible ? 1 : 0) + (allyTitle.visible ? 1 : 0)
            const gaps = Math.max(0, sections - 1) * 6 + Math.max(0, eRows - 1) * 8 + Math.max(0, aRows - 1) * 8
            return Math.max(0.5, Math.min(fitHeight((height - labels - gaps - 4) / rows),
                nE > 0 ? fitWidth(eCols, 16) : Infinity, nA > 0 ? fitWidth(aCols, 16) : Infinity))
        }
        readonly property real eCell: screen.duel ? screen.cell * 0.6 : portrait ? Math.max(0.5, Math.min(
            fitWidth(Math.min(5, Math.max(1, nE + nA)), 6), fitHeight((height - (pRows - 1) * 6 - 4) / pRows))) : desktopCell
        readonly property real aCell: eCell
        function boardOf(i) { // opponent index -> board item (for projectiles)
            const p = game.opponents[i]
            for (const rep of [repE, repA, repPE, repPA]) for (let k = 0; k < rep.count; ++k) { const it = rep.itemAt(k); if (it && it.player === p) return it.boardItem }
            return null
        }
        Column {
            anchors.horizontalCenter: parent.horizontalCenter; spacing: 6
            Grid {
                visible: portrait; spacing: 6; columns: Math.min(5, oppArea.nE + oppArea.nA)
                Repeater { id: repPE; model: portrait ? screen.enemies : []; delegate: MiniBoard { required property var modelData; player: modelData; cell: oppArea.eCell } }
                Repeater { id: repPA; model: portrait ? screen.allies : []; delegate: MiniBoard { required property var modelData; player: modelData; cell: oppArea.eCell; ally: true } }
            }
            Text { id: enemyTitle; visible: !portrait && oppArea.nE > 0 && oppArea.nA > 0; text: qsTr("對手隊伍"); color: Theme.enemy; font.pixelSize: 14; font.bold: true; font.letterSpacing: 2 }
            Grid {
                visible: !portrait; columns: oppArea.eCols; columnSpacing: 16; rowSpacing: 8
                Repeater { id: repE; model: portrait ? [] : screen.enemies; delegate: MiniBoard { required property var modelData; player: modelData; cell: oppArea.eCell } }
            }
            Text { id: allyTitle; visible: !portrait && oppArea.nA > 0; text: qsTr("隊友"); color: Theme.ally; font.pixelSize: 14; font.bold: true; font.letterSpacing: 2 }
            Grid {
                visible: !portrait && oppArea.nA > 0; columns: oppArea.aCols; columnSpacing: 16; rowSpacing: 8
                Repeater { id: repA; model: portrait ? [] : screen.allies; delegate: MiniBoard { required property var modelData; player: modelData; cell: oppArea.aCell; ally: true } }
            }
        }
    }

    // ---------------- main field ----------------
    Item {
        id: shaker
        x: screen.duel ? (screen.width - (core.width + screen.duelGap + screen.duelMiniW)) / 2 : (screen.coreW - core.width) / 2 + screen.pad
        y: screen.topH + screen.oppH + screen.pad + screen.stripH + Math.max(0, (screen.coreH - screen.stripH - core.height) / 2)
        width: core.width; height: core.height
        function shake(amount) {
            if (Theme.reducedMotion) return
            shakeAnim.amount = amount * screen.cell; shakeAnim.restart()
        }
        SequentialAnimation {
            id: shakeAnim
            property real amount: 4
            NumberAnimation { target: core; property: "y"; to: shakeAnim.amount; duration: 40; easing.type: Easing.OutQuad }
            NumberAnimation { target: core; property: "y"; to: -shakeAnim.amount * 0.4; duration: 60 }
            NumberAnimation { target: core; property: "y"; to: 0; duration: 90; easing.type: Easing.OutBack }
        }

        Row {
            id: core
            spacing: screen.cell * 0.45

            component Label: Text { color: Theme.textDim; font.pixelSize: Math.max(10, screen.cell * 0.55); font.bold: true; font.letterSpacing: 2 }

            // left column: hold + stats + effects
            Column {
                visible: !screen.portraitSolo
                width: screen.cell * screen.sideK; spacing: screen.cell * 0.45
                Label { text: qsTr("暫存") }
                GlassPanel {
                    width: parent.width; height: screen.cell * 3.2; elevation: 1
                    BoardItem { anchors.fill: parent; anchors.margins: 6; previewMode: true; previewType: game.me.hold; theme: win.boardTheme; dimmed: game.me.holdUsed || game.me.holdLocked; symbols: prefs.colorblind }
                    Item {   // hold_lock: chain + padlock
                        anchors.fill: parent; visible: game.me.holdLocked
                        Rectangle { anchors.centerIn: parent; width: parent.width * 1.1; height: Math.max(3, screen.cell * 0.22); rotation: 18; color: "#c9a227"; radius: 2 }
                        Rectangle { anchors.centerIn: parent; width: parent.width * 1.1; height: Math.max(3, screen.cell * 0.22); rotation: -18; color: "#c9a227"; radius: 2 }
                        Item {
                            anchors.centerIn: parent; width: screen.cell * 1.4; height: screen.cell * 1.6
                            Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 0; width: parent.width * 0.7; height: parent.height * 0.55; radius: width / 2; color: "transparent"; border.color: Theme.accent; border.width: Math.max(2, screen.cell * 0.16) }
                            Rectangle { y: parent.height * 0.38; width: parent.width; height: parent.height * 0.62; radius: 4; color: Theme.accent
                                Rectangle { anchors.centerIn: parent; width: parent.width * 0.16; height: parent.height * 0.4; radius: 2; color: "#5a4300" } }
                        }
                    }
                }
                GlassPanel {
                    width: parent.width; height: statCol.implicitHeight + screen.cell * 0.9; elevation: 1
                    Column {
                        id: statCol; x: screen.cell * 0.45; y: screen.cell * 0.45; spacing: screen.cell * 0.3
                        component Stat: Column {
                            property string label
                            property var value
                            Label { text: parent.label }
                            Text { width: screen.cell * screen.sideK - screen.cell * 0.9; text: parent.value; color: Theme.text; font.pixelSize: Math.max(14, screen.cell * 1.0); font.bold: true
                                   fontSizeMode: Text.HorizontalFit; minimumPixelSize: 10 }   // long scores shrink, never clip
                        }
                        Stat { label: qsTr("分數"); value: game.me.score }
                        Stat { label: qsTr("消行"); value: game.me.lines }
                        Stat { label: qsTr("等級"); value: game.me.level }
                    }
                }
                Column {   // active effect chips: icon + remaining-time ring + seconds + source + counter mark
                    width: parent.width; spacing: 8
                    Repeater {
                        model: game.me.effects
                        delegate: StatusChip {
                            required property string modelData
                            required property int index
                            kind: modelData; size: Math.max(28, screen.cell * 1.3)
                            progress: game.me.effectProgress[index] !== undefined ? game.me.effectProgress[index] : -1
                            seconds: game.me.effectSeconds[index] !== undefined ? game.me.effectSeconds[index] : -1
                            source: screen.sourceText(modelData)
                            counterable: Theme.counterable(modelData)
                            detailed: screen.cell * 4.6 >= 150
                        }
                    }
                }
            }

            // garbage meter
            Item {
                width: Math.max(6, screen.cell * 0.55); height: screen.cell * 20
                Rectangle { anchors.fill: parent; radius: 3; color: "#0a0f2a"; border.color: "#1e2a66" }
                Rectangle {
                    id: garbageFill
                    anchors.bottom: parent.bottom; width: parent.width; radius: 3
                    height: Math.min(20, game.me.pendingGarbage) * screen.cell
                    gradient: Gradient { GradientStop { position: 0; color: game.me.pendingGarbage >= 8 ? "#ff8aa0" : "#ffe680" } GradientStop { position: 1; color: game.me.pendingGarbage >= 8 ? Theme.danger : "#ff9d2e" } }
                    Behavior on height { enabled: !Theme.reducedMotion; NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
                    SequentialAnimation on opacity { running: game.me.pendingGarbage >= 4 && !Theme.reducedMotion; loops: Animation.Infinite
                        NumberAnimation { to: 0.45; duration: 260 } NumberAnimation { to: 1; duration: 260 } }
                }
            }

            // the well
            Item {
                id: well
                width: screen.cell * 10; height: screen.cell * 20
                Rectangle {   // outer glow frame (danger pulse)
                    id: frameGlow
                    anchors.fill: parent; anchors.margins: -6; radius: 8; color: "transparent"
                    border.width: 3
                    border.color: game.me.danger ? Theme.danger : Theme.neon
                    opacity: 0.45
                    SequentialAnimation on opacity { running: game.me.danger && game.running && !Theme.reducedMotion; loops: Animation.Infinite
                        NumberAnimation { to: 1; duration: 320 } NumberAnimation { to: 0.35; duration: 320 } }
                }
                Rectangle { anchors.fill: parent; anchors.margins: -2; radius: 4; color: "transparent"; border.color: "#7fffffff"; border.width: 1; opacity: 0.25 }
                // targeted-by indicator (kept with reduced motion: static border + label, no pulse)
                Rectangle {
                    anchors.fill: parent; anchors.margins: -10; radius: 10; color: "transparent"
                    visible: screen.threatCount > 0
                    border.color: Theme.enemy; border.width: 3
                    SequentialAnimation on opacity { running: parent.visible && !Theme.reducedMotion; loops: Animation.Infinite
                        NumberAnimation { to: 0.45; duration: 500 } NumberAnimation { to: 1; duration: 500 } }
                }
                Rectangle {
                    visible: screen.threatCount > 0
                    anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.top; anchors.bottomMargin: 14
                    width: threatText.implicitWidth + 20; height: 26; radius: 13
                    color: "#e0300a28"; border.color: Theme.enemy
                    Text {
                        id: threatText; anchors.centerIn: parent
                        text: screen.threatCount === 1 ? qsTr("效果來源：%1・%2 秒").arg(screen.sourceNames[0]).arg(screen.threatSeconds)
                                                        : qsTr("受到 %1 個來源的效果影響・%2 秒").arg(screen.threatCount).arg(screen.threatSeconds)
                        color: "white"; font.pixelSize: 13; font.bold: true
                    }
                }
                BoardItem {
                    id: board
                    anchors.fill: parent
                    player: game.me; theme: win.boardTheme; symbols: prefs.colorblind
                    SequentialAnimation on x {
                        running: game.me.shaking && !Theme.reducedMotion; loops: Animation.Infinite
                        NumberAnimation { to: screen.cell * 0.25; duration: 45 } NumberAnimation { to: -screen.cell * 0.25; duration: 90 } NumberAnimation { to: 0; duration: 45 }
                    }
                }
                StatusFx { anchors.fill: parent; player: game.me; cell: screen.cell }

                // hard-drop trail
                Rectangle {
                    id: trail
                    opacity: 0
                    gradient: Gradient { GradientStop { position: 0; color: "#00ffffff" } GradientStop { position: 1; color: "#90ffffff" } }
                    NumberAnimation on opacity { id: trailAnim; running: false; from: 0.9; to: 0; duration: 220; easing.type: Easing.OutQuad }
                }
                // lock flash on landing cells
                Repeater {
                    id: lockFlash
                    model: []
                    delegate: Rectangle {
                        required property var modelData
                        x: modelData.x * screen.cell; y: (19 - modelData.y) * screen.cell
                        width: screen.cell; height: screen.cell; radius: 3; color: "white"
                        NumberAnimation on opacity { from: 0.75; to: 0; duration: 180; running: true }
                    }
                }
                // line clear sweep bars (clipped: the moving highlight must never leave the well)
                Item { anchors.fill: parent; clip: true
                Repeater {
                    id: sweeps
                    model: []
                    delegate: Item {
                        required property var modelData
                        y: (19 - modelData) * screen.cell; width: well.width; height: screen.cell
                        Rectangle { anchors.fill: parent; color: "white"; NumberAnimation on opacity { from: 0.9; to: 0; duration: 300 } }
                        Rectangle {
                            height: parent.height; width: parent.width * 0.35
                            gradient: Gradient { orientation: Gradient.Horizontal
                                GradientStop { position: 0; color: "#00ffffff" } GradientStop { position: 0.7; color: Theme.neon } GradientStop { position: 1; color: "#00ffffff" } }
                            NumberAnimation on x { from: -well.width * 0.35; to: well.width; duration: 280; easing.type: Easing.OutCubic }
                        }
                    }
                }
                }
                Timer { id: sweepClear; interval: 350; onTriggered: { sweeps.model = []; lockFlash.model = [] } }

                // shatter particles (clipped to the well)
                Item {
                anchors.fill: parent; clip: true
                ParticleSystem { id: ps; running: !Theme.reducedMotion }
                // line-clear dust: many tiny soft glow motes (8-15% of a cell), tinted per cleared row,
                // short life, slight upward float + drag. One emitter per tint slot; total capped by maximumEmitted.
                Repeater {
                    id: dust
                    model: 4
                    delegate: Item {
                        required property int index
                        property alias em: dustEm
                        anchors.fill: parent
                        Emitter {
                            id: dustEm; system: ps; group: "dust" + parent.index
                            width: well.width; height: screen.cell
                            enabled: false; maximumEmitted: 260
                            lifeSpan: 600; lifeSpanVariation: 200
                            size: Math.max(2, screen.cell * 0.14); sizeVariation: screen.cell * 0.04; endSize: Math.max(1, screen.cell * 0.05)
                            velocity: AngleDirection { angle: 270; angleVariation: 80; magnitude: screen.cell * 3.2; magnitudeVariation: screen.cell * 2.2 }
                            acceleration: PointDirection { y: -screen.cell * 1.2; xVariation: screen.cell * 0.8 }   // gentle float
                        }
                        ImageParticle {
                            id: dustImg
                            system: ps; groups: ["dust" + parent.index]
                            source: "qrc:///particleresources/glowdot.png"
                            color: "white"; colorVariation: 0.08; alpha: 0.9; alphaVariation: 0.3
                            entryEffect: ImageParticle.None
                        }
                        Friction { system: ps; groups: ["dust" + parent.index]; factor: 2.2 }   // air drag
                        function tint(c) { dustImg.color = c }
                    }
                }
                Emitter {
                    id: burst4; system: ps; group: "spark"
                    anchors.centerIn: parent; width: 4; height: 4
                    enabled: false; lifeSpan: 900; lifeSpanVariation: 300; size: screen.cell * 0.35; endSize: 0
                    velocity: AngleDirection { angleVariation: 360; magnitude: screen.cell * 16; magnitudeVariation: screen.cell * 8 }
                }
                ItemParticle {
                    system: ps; groups: ["spark"]
                    delegate: Rectangle { width: screen.cell * 0.3; height: width; radius: width / 2; color: Theme.accent }
                }
                }
                // clear flash: edge vignette only, peak 15% (no full-board wash)
                Item { id: flash; anchors.fill: parent; opacity: 0
                    property color color: Theme.neon
                    Rectangle { anchors.fill: parent; gradient: Gradient { orientation: Gradient.Horizontal
                        GradientStop { position: 0; color: flash.color } GradientStop { position: 0.15; color: "transparent" }
                        GradientStop { position: 0.85; color: "transparent" } GradientStop { position: 1; color: flash.color } } }
                    NumberAnimation on opacity { id: flashAnim; running: false; from: 0.15; to: 0; duration: 300 } }

                // instant garbage slam
                Rectangle { id: slam; anchors.fill: parent; color: "transparent"; border.color: Theme.danger; border.width: screen.cell * 0.5; opacity: 0
                    NumberAnimation on opacity { id: slamAnim; running: false; from: 0.6; to: 0; duration: 420 } }

                // callout text (T-SPIN / COMBO / B2B / 4 LINES / PERFECT CLEAR)
                Column {
                    id: callout
                    anchors.horizontalCenter: parent.horizontalCenter; y: screen.freeY(implicitHeight)
                    spacing: 2; opacity: 0
                    property string title: ""
                    property string sub: ""
                    property color col: Theme.accent
                    Text { anchors.horizontalCenter: parent.horizontalCenter; text: callout.title; color: callout.col; font.pixelSize: screen.cell * 1.5; font.bold: true; style: Text.Outline; styleColor: "#000000" }
                    Text { anchors.horizontalCenter: parent.horizontalCenter; text: callout.sub; color: "white"; font.pixelSize: screen.cell * 0.8; font.bold: true; style: Text.Outline; styleColor: "#000000"; visible: text !== "" }
                    function show(t, s, c) {
                        title = t; sub = s; col = c
                        if (Theme.reducedMotion) { opacity = 1; calloutHide.restart(); return }
                        calloutAnim.restart()
                    }
                    Timer { id: calloutHide; interval: 900; onTriggered: callout.opacity = 0 }
                    SequentialAnimation {
                        id: calloutAnim
                        ParallelAnimation {
                            NumberAnimation { target: callout; property: "opacity"; from: 0; to: 1; duration: 90 }
                            NumberAnimation { target: callout; property: "scale"; from: 1.8; to: 1; duration: 220; easing.type: Easing.OutBack }
                        }
                        PauseAnimation { duration: 650 }
                        ParallelAnimation {
                            NumberAnimation { target: callout; property: "opacity"; to: 0; duration: 260 }
                            NumberAnimation { target: callout; property: "scale"; to: 0.9; duration: 260 }
                        }
                        PropertyAction { target: callout; property: "y"; value: well.height * 0.3 }
                    }
                }

                Connections {
                    target: game
                    function onPieceLocked(cells) {
                        lockFlash.model = cells; sweepClear.restart()
                        if (!Theme.reducedMotion) { bump.restart() }
                    }
                    function onHardDropped(x0, x1, fromRow, toRow) {
                        trail.x = x0 * screen.cell; trail.width = (x1 - x0 + 1) * screen.cell
                        trail.y = (19 - fromRow) * screen.cell; trail.height = (fromRow - toRow) * screen.cell
                        if (!Theme.reducedMotion) trailAnim.restart()
                        shaker.shake(0.12)
                    }
                    function onCleared(lines, rows, tSpin, mini, b2b, pc, combo) {
                        PerfStats.markFirstUse(qsTr("消行特效"))
                        sweeps.model = rows; sweepClear.restart()
                        if (!Theme.reducedMotion) {
                            // dust per row, colours taken from the row's own blocks (before removal)
                            let slot = 0
                            const per = lines >= 4 ? 90 : 70
                            for (const r of rows) {
                                const types = game.clearedRowTypes(r)
                                const d = dust.itemAt(slot++ % 4); if (!d) continue
                                d.tint(types.length ? board.colorOf(types[Math.floor(types.length / 2)]) : Theme.neon)
                                d.em.y = (19 - r) * screen.cell; d.em.burst(per)
                            }
                            flash.color = lines >= 4 ? Theme.accent : Theme.neon; flashAnim.restart()
                        }
                        if (lines >= 4) { burst4.burst(Theme.reducedMotion ? 0 : 60); shaker.shake(0.45) }
                        let t = "", s = "", c = Theme.accent
                        if (pc) { t = qsTr("全部清除！"); c = "#ffffff" }
                        else if (tSpin) { t = mini ? qsTr("T 旋 迷你") : qsTr("T 旋"); c = Theme.neon2 }
                        else if (lines >= 4) { t = qsTr("四行消除"); c = Theme.accent }
                        else if (combo >= 2) { t = qsTr("連擊 ×%1").arg(combo); c = Theme.neon }
                        const extra = []
                        if (b2b) extra.push(qsTr("背靠背"))
                        if (combo >= 2 && t.indexOf("×") < 0) extra.push(qsTr("連擊 ×%1").arg(combo))
                        if (t !== "") callout.show(t, extra.join(qsTr("・")), c)
                        else if (extra.length) callout.show(extra[0], "", Theme.neon)
                        if (pc) pcCelebration.start()
                    }
                    function onItemCast(fromView, toView, kind) {
                        PerfStats.markFirstUse(qsTr("道具特效"))
                        if (toView === -1 && fromView !== -1) { const m = Object.assign({}, screen.sourceOf); const n = screen.nameOfView(fromView); const l = (m[kind] || []).slice(); if (l.indexOf(n) < 0) l.push(n); m[kind] = l; screen.sourceOf = m }
                        if (toView === -1 && kind === "instant_garbage") { slamAnim.restart(); shaker.shake(0.5) }
                        fxLayer.launch(fromView, toView, kind)
                    }
                }
                SequentialAnimation {   // tiny board bump on lock
                    id: bump
                    NumberAnimation { target: board; property: "y"; to: screen.cell * 0.06; duration: 40 }
                    NumberAnimation { target: board; property: "y"; to: 0; duration: 90; easing.type: Easing.OutQuad }
                }
                // perfect clear celebration
                Item {
                    id: pcCelebration
                    anchors.fill: parent; visible: false
                    function start() { if (Theme.reducedMotion) return; visible = true; pcRing.scale = 0.2; pcAnim.restart() }
                    Rectangle { id: pcRing; anchors.centerIn: parent; width: parent.width; height: width; radius: width / 2; color: "transparent"; border.color: "white"; border.width: 6 }
                    SequentialAnimation {
                        id: pcAnim
                        ParallelAnimation {
                            NumberAnimation { target: pcRing; property: "scale"; from: 0.2; to: 2.2; duration: 700; easing.type: Easing.OutCubic }
                            NumberAnimation { target: pcRing; property: "opacity"; from: 1; to: 0; duration: 700 }
                            ScriptAction { script: burst4.burst(200) }
                        }
                        PropertyAction { target: pcCelebration; property: "visible"; value: false }
                    }
                }

                // pause / stall overlay
                Rectangle {
                    anchors.fill: parent; color: "#b0000010"; visible: game.paused || game.stalled
                    Text {
                        anchors.centerIn: parent; color: Theme.neon; font.pixelSize: Math.max(16, screen.cell * 1.1); font.bold: true
                        text: game.paused ? qsTr("暫停中") : game.stallText
                        width: parent.width - 16; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                    }
                    IconButton {   // big resume target on the paused well (touch friendly)
                        visible: game.paused
                        anchors.horizontalCenter: parent.horizontalCenter; y: parent.height / 2 + Math.max(24, screen.cell * 1.6)
                        implicitWidth: Math.max(56, screen.cell * 3); implicitHeight: implicitWidth * 0.8; primary: true
                        iconName: "resume"; fallback: "▶"; tip: qsTr("繼續")
                        onClicked: { game.togglePause(); screen.forceActiveFocus() }
                    }
                }
                // countdown 3-2-1
                Text {
                    id: countdownText
                    anchors.centerIn: parent
                    visible: game.countdown > 0
                    text: game.countdown
                    color: "white"; font.pixelSize: screen.cell * 5; font.bold: true
                    style: Text.Outline; styleColor: Theme.neon
                    onTextChanged: if (!Theme.reducedMotion) cdAnim.restart()
                    ParallelAnimation {
                        id: cdAnim
                        NumberAnimation { target: countdownText; property: "scale"; from: 1.8; to: 1; duration: 380; easing.type: Easing.OutBack }
                        NumberAnimation { target: countdownText; property: "opacity"; from: 0; to: 1; duration: 200 }
                    }
                }
            }

            // next queue (+ preview_hide fog)
            Column {
                visible: !screen.portraitSolo
                width: screen.cell * screen.sideK; spacing: screen.cell * 0.3
                Label { text: qsTr("下一個") }
                Item {
                    width: parent.width; height: nextCol.height
                    Column {
                        id: nextCol; width: parent.width; spacing: screen.cell * 0.3
                        Repeater {
                            model: 5
                            delegate: GlassPanel {
                                required property int index
                                width: parent.width; height: screen.cell * (index === 0 ? 3.2 : 2.4); elevation: index === 0 ? 2 : 1
                                borderColor: index === 0 ? Theme.neon : Theme.glassBorder
                                BoardItem { anchors.fill: parent; anchors.margins: 5; previewMode: true; previewType: game.me.next[index] || 0; theme: win.boardTheme; symbols: prefs.colorblind }
                            }
                        }
                    }
                    Rectangle {   // fog / static
                        anchors.fill: parent; radius: 8; visible: game.me.previewHidden
                        gradient: Gradient { GradientStop { position: 0; color: "#e0281a4a" } GradientStop { position: 1; color: "#f0140c28" } }
                        Repeater {
                            model: 26
                            delegate: Rectangle {
                                required property int index
                                width: parent.width * (0.3 + (index * 37 % 50) / 100); height: 2; radius: 1
                                x: (index * 53) % Math.max(1, parent.width - width); color: "#b38cff"; opacity: 0.35
                                NumberAnimation on y { from: 0; to: nextCol.height; duration: 700 + index * 61; loops: Animation.Infinite; running: parent.visible && !Theme.reducedMotion }
                            }
                        }
                        Text { anchors.centerIn: parent; text: qsTr("迷霧"); color: "#d9c4ff"; font.pixelSize: screen.cell * 0.8; font.bold: true }
                    }
                }
            }
        }
    }

    // ---------------- portrait solo strip: hold | stats | next x2 ----------------
    Row {
        visible: screen.portraitSolo
        x: shaker.x; y: shaker.y - screen.stripH
        width: core.width; height: screen.stripH - screen.cell * 0.3
        spacing: screen.cell * 0.2
        component Tile: GlassPanel {
            id: tile
            property int type: 0
            property bool dim: false
            property string caption
            height: parent.height; elevation: 1
            Text { x: 4; y: 2; text: tile.caption; color: Theme.textDim; font.pixelSize: Math.max(9, screen.cell * 0.4); font.bold: true }
            BoardItem { anchors.fill: parent; anchors.margins: 4; anchors.topMargin: screen.cell * 0.5; previewMode: true; previewType: tile.type
                        theme: win.boardTheme; dimmed: tile.dim; symbols: prefs.colorblind }
        }
        Tile { width: screen.cell * 2.6; caption: qsTr("暫存"); type: game.me.hold; dim: game.me.holdUsed || game.me.holdLocked }
        GlassPanel {
            width: core.width - screen.cell * (2.6 + 2.6 + 1.9) - screen.cell * 0.6; height: parent.height; elevation: 1
            Column {
                anchors.fill: parent; anchors.margins: screen.cell * 0.15; spacing: -screen.cell * 0.08
                Repeater {
                    model: [[qsTr("分數"), game.me.score], [qsTr("消行"), game.me.lines], [qsTr("等級"), game.me.level]]
                    delegate: Row {
                        required property var modelData
                        spacing: screen.cell * 0.25
                        Text { text: modelData[0]; color: Theme.textDim; font.pixelSize: Math.max(9, screen.cell * 0.4); font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                        Text { text: modelData[1]; color: Theme.text; font.pixelSize: Math.max(9, screen.cell * 0.46); font.bold: true }
                    }
                }
            }
        }
        Tile { width: screen.cell * 2.6; caption: qsTr("下一個"); type: game.me.previewHidden ? 0 : (game.me.next[0] || 0); borderColor: Theme.neon }
        Tile { width: screen.cell * 1.9; type: game.me.previewHidden ? 0 : (game.me.next[1] || 0) }
    }

    // ---------------- item cast / projectile layer ----------------
    Item {
        id: fxLayer
        anchors.fill: parent
        z: 50
        function targetItem(view) { return view === -1 ? board : oppArea.boardOf(view) }
        function launch(fromView, toView, kind) {
            const a = targetItem(fromView), b = targetItem(toView)
            if (!a || !b) return
            const pa = a.mapToItem(fxLayer, a.width / 2, a.height / 2), pb = b.mapToItem(fxLayer, b.width / 2, b.height / 2)
            // label only for casts that involve the local main board; mini boards get icon/ring only
            const mine = fromView === -1 || toView === -1
            castComp.createObject(fxLayer, { x0: pa.x, y0: pa.y, x1: pb.x, y1: pb.y, kind: kind, color: Theme.effectColor(kind),
                                             label: mine ? Theme.effectLabel(kind) : "", mineCaster: fromView === -1, size: Math.max(20, screen.cell * 1.2), self: fromView === toView,
                                             ringW: b.width, ringH: b.height, onMain: toView === -1 })
        }
        Component {
            id: castComp
            Item {
                id: cast
                property real x0; property real y0; property real x1; property real y1
                property color color: "white"
                property string label
                property real size: 30
                property bool self: false
                property real t: 0
                property real tele: 1
                SequentialAnimation on tele { running: true
                    PauseAnimation { duration: 300 } NumberAnimation { to: 0; duration: 150 } }
                property string kind
                property bool mineCaster: false
                property bool onMain: false
                property real ringW: 100
                property real ringH: 200
                Rectangle {   // telegraph line caster -> target, ~0.4 s (also drawn with reduced motion)
                    readonly property real dx: cast.x1 - cast.x0
                    readonly property real dy: cast.y1 - cast.y0
                    visible: !cast.self
                    x: cast.x0; y: cast.y0 - height / 2
                    width: Math.sqrt(dx * dx + dy * dy); height: 3; radius: 1.5
                    transformOrigin: Item.Left
                    rotation: Math.atan2(dy, dx) * 180 / Math.PI
                    color: cast.color
                    opacity: cast.tele
                }
                Rectangle {   // caster: thin ring pulse (main board only; mini boards get badges only)
                    visible: cast.mineCaster
                    x: cast.x0 - width / 2; y: cast.y0 - height / 2; width: cast.size * 2.4; height: width; radius: width / 2
                    color: "transparent"; border.color: cast.color; border.width: 2
                    scale: 0.4 + cast.t * 1.2; opacity: (1 - cast.t) * 0.8
                }
                Rectangle {   // projectile: small icon token with a short glow
                    visible: !cast.self && cast.t < 0.95
                    x: cast.x0 + (cast.x1 - cast.x0) * cast.t - width / 2
                    y: cast.y0 + (cast.y1 - cast.y0) * cast.t - Math.sin(cast.t * Math.PI) * 60 - height / 2
                    width: cast.size; height: width; radius: width / 2
                    color: "#e00a0f2a"; border.color: cast.color; border.width: 2
                    EffectIcon { anchors.centerIn: parent; width: parent.width * 0.62; height: width; kind: cast.kind }
                }
                Rectangle {   // target: border glow pulse sized to the target board (does not cover it)
                    x: cast.x1 - width / 2; y: cast.y1 - height / 2
                    width: cast.ringW + 8; height: cast.ringH + 8; radius: 6
                    color: "transparent"; border.color: cast.color; border.width: 3
                    opacity: cast.t > 0.7 ? (1 - cast.t) / 0.3 : 0
                }
                Text {
                    visible: cast.label !== ""
                    x: cast.x1 - width / 2
                    // on the local board keep clear of the active piece; elsewhere centred on the target
                    y: cast.onMain ? board.mapToItem(fxLayer, 0, screen.freeY(height)).y : cast.y1 - height / 2 - cast.t * 16
                    text: cast.label; color: cast.color; font.bold: true; font.pixelSize: cast.size * 1.1
                    style: Text.Outline; styleColor: "black"
                    opacity: cast.t < 0.5 ? cast.t * 2 : 1 - (cast.t - 0.5) * 2
                }
                NumberAnimation on t { from: 0; to: 1; duration: Theme.reducedMotion ? 450 : 800; easing.type: Easing.InOutQuad; running: true
                    onFinished: cast.destroy() }
            }
        }
    }

    ItemHotbar {
        id: hotbar
        visible: screen.showHotbar
        width: screen.portrait ? screen.width - 24 : Math.min(shaker.width, 640); height: screen.hotbarH - 10
        x: screen.portrait ? 12 : shaker.x + (shaker.width - width) / 2
        y: shaker.y + shaker.height + 10
        cell: screen.cell
    }

    ConfirmDialog {
        id: leaveConfirm
        z: 100
        title: screen.online || game.mode === GameSession.P2P ? qsTr("確定投降？") : qsTr("確定離開這一局？")
        message: screen.online ? qsTr("投降會判定為落敗。") : qsTr("目前進度不會保存。")
        confirmText: screen.online || game.mode === GameSession.P2P ? qsTr("投降") : qsTr("離開")
        onOpened: if (game.mode === GameSession.Solo || game.mode === GameSession.VsCpu) { if (!game.paused) { game.togglePause(); pausedByDialog = true } }
        onCancelled: { if (pausedByDialog) game.togglePause(); pausedByDialog = false; screen.forceActiveFocus() }
        onConfirmed: { pausedByDialog = false; win.goMenu() }
        property bool pausedByDialog: false
    }

    TouchControls {
        visible: win.showTouch
        split: screen.splitTouch
        sideWidth: shaker.x - 26
        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
        anchors.margins: screen.mobileSolo ? 6 : 10
        height: screen.splitTouch ? screen.height - screen.topH - 12 : screen.touchH - (screen.mobileSolo ? 6 : 10)
    }
}

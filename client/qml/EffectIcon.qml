import QtQuick
import BlockClash

// Vector icon for an item EffectKind, drawn in code (no image assets). Repaints only on kind/color/size change.
Canvas {
    id: ic
    property string kind
    property color color: Theme.effectColor(kind)
    property real stroke: Math.max(1.5, width * 0.09)
    implicitWidth: 24; implicitHeight: 24
    onKindChanged: requestPaint()
    onColorChanged: requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()
    renderStrategy: Canvas.Cooperative
    onPaint: {
        const c = getContext("2d"); c.reset()
        const w = width, h = height, s = Math.min(w, h)
        c.save(); c.translate((w - s) / 2, (h - s) / 2); c.scale(s / 24, s / 24)
        c.strokeStyle = ic.color; c.fillStyle = ic.color
        c.lineWidth = ic.stroke * 24 / s; c.lineCap = "round"; c.lineJoin = "round"
        function chevron(y, up) { c.beginPath(); c.moveTo(5, up ? y + 4 : y); c.lineTo(12, up ? y - 3 : y + 7); c.lineTo(19, up ? y + 4 : y); c.stroke() }
        switch (ic.kind) {
        case "gravity_up":       // fast fall: triple down chevrons
            chevron(3, false); chevron(9, false); chevron(15, false); break
        case "gravity_down":     // slow: clock
            c.beginPath(); c.arc(12, 12, 8.5, 0, Math.PI * 2); c.stroke()
            c.beginPath(); c.moveTo(12, 7); c.lineTo(12, 12); c.lineTo(16, 14); c.stroke(); break
        case "preview_hide":     // eye with slash
            c.beginPath(); c.moveTo(2.5, 12); c.quadraticCurveTo(12, 3, 21.5, 12); c.quadraticCurveTo(12, 21, 2.5, 12); c.stroke()
            c.beginPath(); c.arc(12, 12, 3, 0, Math.PI * 2); c.fill()
            c.beginPath(); c.moveTo(4, 20); c.lineTo(20, 4); c.stroke(); break
        case "garbage_shield":   // shield
            c.beginPath(); c.moveTo(12, 2.5); c.lineTo(20, 5.5); c.lineTo(19, 13); c.quadraticCurveTo(17, 19, 12, 21.5)
            c.quadraticCurveTo(7, 19, 5, 13); c.lineTo(4, 5.5); c.closePath(); c.stroke()
            c.beginPath(); c.moveTo(8.5, 12); c.lineTo(11, 14.5); c.lineTo(15.5, 9.5); c.stroke(); break
        case "instant_garbage":  // bricks + impact arrow
            c.fillRect(3, 15, 8, 5); c.fillRect(13, 15, 8, 5)
            c.beginPath(); c.moveTo(12, 2.5); c.lineTo(12, 11); c.stroke()
            c.beginPath(); c.moveTo(8, 8); c.lineTo(12, 12); c.lineTo(16, 8); c.stroke(); break
        case "hold_lock":        // padlock
            c.beginPath(); c.arc(12, 10, 4.5, Math.PI, 0); c.lineTo(16.5, 11); c.moveTo(7.5, 11); c.lineTo(7.5, 10); c.stroke()
            c.fillRect(5, 11, 14, 10)
            c.fillStyle = "#101530"; c.fillRect(11, 14, 2, 4); break
        case "board_shake":      // zigzag + side marks
            c.beginPath(); c.moveTo(3, 12); c.lineTo(7, 6); c.lineTo(11, 18); c.lineTo(15, 6); c.lineTo(19, 18); c.lineTo(21, 12); c.stroke(); break
        case "asset_theme":      // palette
            c.beginPath(); c.arc(12, 12, 8.5, 0, Math.PI * 2); c.stroke()
            for (const p of [[9, 9], [15, 9], [9, 15]]) { c.beginPath(); c.arc(p[0], p[1], 1.6, 0, Math.PI * 2); c.fill() }
            break
        case "asset_skin":       // block cube
            c.beginPath(); c.moveTo(12, 3); c.lineTo(20, 7.5); c.lineTo(20, 16.5); c.lineTo(12, 21); c.lineTo(4, 16.5); c.lineTo(4, 7.5); c.closePath(); c.stroke()
            c.beginPath(); c.moveTo(4, 7.5); c.lineTo(12, 12); c.lineTo(20, 7.5); c.moveTo(12, 12); c.lineTo(12, 21); c.stroke(); break
        case "asset_effect":     // sparkle
            c.beginPath(); c.moveTo(12, 3); c.quadraticCurveTo(13, 11, 21, 12); c.quadraticCurveTo(13, 13, 12, 21)
            c.quadraticCurveTo(11, 13, 3, 12); c.quadraticCurveTo(11, 11, 12, 3); c.fill(); break
        default:                 // generic item box
            c.strokeRect(5, 8, 14, 12); c.beginPath(); c.moveTo(4, 8); c.lineTo(12, 4); c.lineTo(20, 8); c.moveTo(12, 8); c.lineTo(12, 20); c.stroke()
        }
        c.restore()
    }
}

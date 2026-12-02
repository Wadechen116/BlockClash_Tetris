#include "BoardItem.h"
#include <QPainter>
#include <QQuickWindow>
#include "BlockMaterial.h"
using namespace blockclash;

BoardItem::BoardItem(QQuickItem* parent) : QQuickPaintedItem(parent) { setAntialiasing(true); }

void BoardItem::setPlayer(PlayerView* v) {
    if (player_ == v) return;
    disconnect(conn_);
    player_ = v;
    if (v) conn_ = connect(v, &PlayerView::boardChanged, this, [this] { update(); });
    emit playerChanged(); update();
}
void BoardItem::setPreviewType(int t) { if (t == previewType_) return; previewType_ = t; emit previewTypeChanged(); update(); }
void BoardItem::setTheme(const QString& t) { if (t == theme_) return; theme_ = t; emit themeChanged(); update(); }
void BoardItem::setShowGrid(bool b) { if (b == showGrid_) return; showGrid_ = b; emit showGridChanged(); update(); }
void BoardItem::setDimmed(bool b) { if (b == dimmed_) return; dimmed_ = b; emit dimmedChanged(); update(); }

QColor BoardItem::pieceColor(const QString& theme, int type) { return BlockMaterials::color(theme, type); }

void BoardItem::setSymbols(bool b) { if (b == symbols_) return; symbols_ = b; emit symbolsChanged(); update(); }

// Per-type shape mark so pieces are identifiable without color.
void BoardItem::drawSymbol(QPainter* p, const QRectF& r, int type) {
    if (!symbols_ || r.width() < 8 || type <= 0) return;
    const QRectF in = r.adjusted(r.width() * 0.3, r.height() * 0.3, -r.width() * 0.3, -r.height() * 0.3);
    p->setPen(QPen(QColor(0, 0, 0, 170), qMax(1.0, r.width() / 12)));
    p->setBrush(Qt::NoBrush);
    switch (type) {
    case 1: p->drawLine(QPointF(in.center().x(), in.top()), QPointF(in.center().x(), in.bottom())); break;   // I: bar
    case 2: p->drawRect(in); break;                                                                         // O: square
    case 3: p->drawPolygon(QPolygonF({QPointF(in.center().x(), in.top()), in.bottomLeft(), in.bottomRight()})); break; // T: triangle
    case 4: p->drawLine(in.bottomLeft(), in.topRight()); break;                                              // S: /
    case 5: p->drawLine(in.topLeft(), in.bottomRight()); break;                                              // Z: backslash
    case 6: p->drawEllipse(in); break;                                                                       // J: circle
    case 7: p->drawLine(QPointF(in.left(), in.center().y()), QPointF(in.right(), in.center().y()));
            p->drawLine(QPointF(in.center().x(), in.top()), QPointF(in.center().x(), in.bottom())); break;  // L: plus
    case 8: p->drawLine(in.topLeft(), in.bottomRight()); p->drawLine(in.bottomLeft(), in.topRight()); break; // garbage: x
    default: break;
    }
}

void BoardItem::drawCell(QPainter* p, const QRectF& r, const QColor& c, bool ghost) {
    const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    const int px = qMax(2, qRound(r.width() * dpr));
    p->drawImage(r, BlockMaterials::tile(BlockMaterials::forTheme(theme_), c, px, ghost));
}

void BoardItem::paint(QPainter* p) {
    if (previewMode_ || previewType_ > 0) { if (previewType_ > 0 && previewType_ <= 7) paintPreview(p); return; }
    const qreal cs = qMin(width() / kCols, height() / kRows);
    const QRectF field((width() - cs * kCols) / 2, (height() - cs * kRows) / 2, cs * kCols, cs * kRows);
    // well: deep gradient + subtle column guides
    const QColor fc = BlockMaterials::fieldColor(theme_);
    QLinearGradient well(field.topLeft(), field.bottomLeft());
    well.setColorAt(0, fc.darker(160)); well.setColorAt(1, fc.lighter(115));
    p->fillRect(field, well);
    if (showGrid_ && cs >= 6) {
        p->setPen(QPen(QColor(255, 255, 255, 14), 1));
        for (int x = 1; x < kCols; ++x) p->drawLine(QPointF(field.left() + x * cs, field.top()), QPointF(field.left() + x * cs, field.bottom()));
        for (int y = 1; y < kRows; ++y) p->drawLine(QPointF(field.left(), field.top() + y * cs), QPointF(field.right(), field.top() + y * cs));
    }
    auto rectAt = [&](int x, int y) { return QRectF(field.left() + x * cs, field.top() + (kRows - 1 - y) * cs, cs, cs); };
    if (player_) {
        for (int y = 0; y < kRows; ++y)
            for (int x = 0; x < kCols; ++x)
                if (uint8_t v = player_->cellAt(x, y)) { drawCell(p, rectAt(x, y), pieceColor(theme_, v)); drawSymbol(p, rectAt(x, y), v); }
        const QColor ac = pieceColor(theme_, player_->activeType());
        for (const auto& c : player_->ghost()) if (c.y >= 0 && c.y < kRows && c.x >= 0 && c.x < kCols) drawCell(p, rectAt(c.x, c.y), ac, true);
        for (const auto& c : player_->active()) if (c.y >= 0 && c.y < kRows && c.x >= 0 && c.x < kCols) { drawCell(p, rectAt(c.x, c.y), ac); drawSymbol(p, rectAt(c.x, c.y), player_->activeType()); }
        if (!player_->alive() || dimmed_) p->fillRect(field, QColor(0, 0, 0, 150));
    }
    // inner vignette for depth
    QLinearGradient top(field.topLeft(), field.topLeft() + QPointF(0, cs * 2));
    top.setColorAt(0, QColor(0, 0, 0, 110)); top.setColorAt(1, QColor(0, 0, 0, 0));
    p->fillRect(QRectF(field.topLeft(), QSizeF(field.width(), cs * 2)), top);
}

void BoardItem::paintPreview(QPainter* p) {
    ActivePiece a; a.type = PieceType(previewType_); a.x = 0; a.y = 0; a.rotation = 0;
    const auto cells = a.cells();
    int minx = 99, maxx = -99, miny = 99, maxy = -99;
    for (const auto& c : cells) { minx = qMin(minx, c.x); maxx = qMax(maxx, c.x); miny = qMin(miny, c.y); maxy = qMax(maxy, c.y); }
    const int w = maxx - minx + 1, h = maxy - miny + 1;
    const qreal cs = qMin(width() / 4.5, height() / 2.5);
    const qreal ox = (width() - w * cs) / 2, oy = (height() - h * cs) / 2;
    QColor col = pieceColor(theme_, previewType_);
    if (dimmed_) col = col.darker(220);
    for (const auto& c : cells) {
        const QRectF r(ox + (c.x - minx) * cs, oy + (maxy - c.y) * cs, cs, cs);
        drawCell(p, r, col); drawSymbol(p, r, previewType_);
    }
}

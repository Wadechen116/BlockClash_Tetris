#pragma once
#include <QPointer>
#include <QQuickPaintedItem>
#include <QtQml/qqmlregistration.h>
#include "PlayerView.h"

// Draws a PlayerView's field (cells, garbage, ghost, active piece) or, when previewType > 0,
// a single piece centered (hold / next boxes).
class BoardItem : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(PlayerView* player READ player WRITE setPlayer NOTIFY playerChanged)
    Q_PROPERTY(int previewType READ previewType WRITE setPreviewType NOTIFY previewTypeChanged)
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY themeChanged)
    Q_PROPERTY(bool showGrid READ showGrid WRITE setShowGrid NOTIFY showGridChanged)
    Q_PROPERTY(bool previewMode READ previewMode WRITE setPreviewMode NOTIFY previewTypeChanged)
    Q_PROPERTY(bool symbols READ symbols WRITE setSymbols NOTIFY symbolsChanged)
    Q_PROPERTY(bool dimmed READ dimmed WRITE setDimmed NOTIFY dimmedChanged)
public:
    explicit BoardItem(QQuickItem* parent = nullptr);
    void paint(QPainter* p) override;

    PlayerView* player() const { return player_; }
    void setPlayer(PlayerView* v);
    int previewType() const { return previewType_; }
    bool previewMode() const { return previewMode_; }
    void setPreviewMode(bool b) { if (b != previewMode_) { previewMode_ = b; emit previewTypeChanged(); update(); } }
    void setPreviewType(int t);
    QString theme() const { return theme_; }
    void setTheme(const QString& t);
    bool showGrid() const { return showGrid_; }
    void setShowGrid(bool b);
    bool symbols() const { return symbols_; }
    void setSymbols(bool b);
    bool dimmed() const { return dimmed_; }
    void setDimmed(bool b);

    static QColor pieceColor(const QString& theme, int type);
    Q_INVOKABLE QColor colorOf(int type) const { return pieceColor(theme_, type); }
signals:
    void playerChanged();
    void previewTypeChanged();
    void themeChanged();
    void showGridChanged();
    void dimmedChanged();
    void symbolsChanged();
private:
    void paintPreview(QPainter* p);
    void drawSymbol(QPainter* p, const QRectF& r, int type);
    void drawCell(QPainter* p, const QRectF& r, const QColor& c, bool ghost = false);
    QPointer<PlayerView> player_;
    QMetaObject::Connection conn_;
    int previewType_ = 0;
    bool previewMode_ = false;   // hold/next box: draw only the piece (nothing when previewType == 0)
    QString theme_ = QStringLiteral("neon");
    bool showGrid_ = true, dimmed_ = false, symbols_ = false;
};

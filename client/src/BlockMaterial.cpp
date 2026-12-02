#include "BlockMaterial.h"
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QRandomGenerator>

namespace {
QList<BlockMaterial> makeAll() {
    BlockMaterial neon{"neon_glass"};
    neon.radius = 0.16; neon.bevel = 0.12; neon.bevelLight = 0.6; neon.bevelShade = 0.5; neon.faceGradient = 0.35;
    neon.specular = 0.6; neon.sheen = 0.22; neon.innerShadow = 0.3; neon.rim = 0.55;
    BlockMaterial gem{"crystal_gem"};
    gem.radius = 0.08; gem.bevel = 0.2; gem.bevelLight = 0.75; gem.bevelShade = 0.6; gem.faceGradient = 0.45;
    gem.specular = 0.75; gem.sheen = 0.3; gem.innerShadow = 0.25; gem.rim = 0.4; gem.facets = 0.28;
    BlockMaterial ceramic{"matte_ceramic"};
    ceramic.radius = 0.2; ceramic.bevel = 0.1; ceramic.bevelLight = 0.35; ceramic.bevelShade = 0.35; ceramic.faceGradient = 0.15;
    ceramic.specular = 0.18; ceramic.sheen = 0.0; ceramic.innerShadow = 0.25; ceramic.rim = 0.2; ceramic.noise = 0.06;
    BlockMaterial metal{"metal"};
    metal.radius = 0.1; metal.bevel = 0.16; metal.bevelLight = 0.7; metal.bevelShade = 0.6; metal.faceGradient = 0.2;
    metal.specular = 0.45; metal.sheen = 0.1; metal.innerShadow = 0.3; metal.rim = 0.45; metal.metal = 0.35;
    return {neon, gem, ceramic, metal};
}
QHash<QString, QImage>& cache() { static QHash<QString, QImage> c; return c; }
QColor mix(const QColor& a, const QColor& b, double t) {
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t, a.alphaF() + (b.alphaF() - a.alphaF()) * t);
}
QColor withA(QColor c, double a) { c.setAlphaF(qBound(0.0, a, 1.0)); return c; }
}

const QList<BlockMaterial>& BlockMaterials::all() { static const QList<BlockMaterial> a = makeAll(); return a; }
const BlockMaterial& BlockMaterials::forTheme(const QString& theme) {
    const auto& a = all();
    if (theme.contains(QLatin1String("crystal"))) return a[1];
    if (theme.contains(QLatin1String("pastel")) || theme.contains(QLatin1String("colorblind")) || theme.contains(QLatin1String("ceramic"))) return a[2];
    if (theme.contains(QLatin1String("mono")) || theme.contains(QLatin1String("metal"))) return a[3];
    return a[0];
}

QColor BlockMaterials::color(const QString& theme, int type) {
    // index: 0 empty, 1 I, 2 O, 3 T, 4 S, 5 Z, 6 J, 7 L, 8 garbage
    static const char* neon[]    = {"#0a1030", "#19e3ff", "#ffd83d", "#b45cff", "#2cf08a", "#ff4466", "#3f7bff", "#ff9a2e", "#5b6684"};
    static const char* crystal[] = {"#0b0f2a", "#46d6ff", "#ffe066", "#d27bff", "#4dffb0", "#ff5c8a", "#5c8dff", "#ffb04d", "#6e7896"};
    static const char* pastel[]  = {"#171c38", "#8fdcec", "#f4e39a", "#cdaef6", "#a9eebf", "#f7a8b8", "#a8bdf5", "#f6c99d", "#7a8199"};
    static const char* mono[]    = {"#0f1218", "#dfe6ee", "#c7cfda", "#afbac8", "#97a3b4", "#7f8ea1", "#69788c", "#556377", "#3a4250"};
    static const char* cb[]      = {"#0b1230", "#56b4e9", "#f0e442", "#cc79a7", "#009e73", "#d55e00", "#0072b2", "#e69f00", "#808080"};   // Okabe-Ito
    const char** pal = neon;
    if (theme.contains(QLatin1String("colorblind"))) pal = cb;
    else if (theme.contains(QLatin1String("crystal"))) pal = crystal;
    else if (theme.contains(QLatin1String("pastel"))) pal = pastel;
    else if (theme.contains(QLatin1String("mono")) || theme.contains(QLatin1String("metal"))) pal = mono;
    return QColor(QLatin1String(pal[(type >= 0 && type <= 8) ? type : 8]));
}
QColor BlockMaterials::fieldColor(const QString& theme) { return color(theme, 0); }
void BlockMaterials::clearCache() { cache().clear(); }

const QImage& BlockMaterials::tile(const BlockMaterial& m, const QColor& c, int px, bool ghost) {
    px = qBound(2, px, 512);
    const QString key = m.id + QLatin1Char('|') + c.name(QColor::HexArgb) + QLatin1Char('|') + QString::number(px) + (ghost ? QStringLiteral("g") : QString());
    auto& ch = cache();
    auto it = ch.find(key);
    if (it == ch.end()) {
        if (ch.size() > 4000) ch.clear();   // bounded (resizes create new sizes)
        it = ch.insert(key, render(m, c, px, ghost));
    }
    return it.value();
}

QImage BlockMaterials::render(const BlockMaterial& m, const QColor& base, int px, bool ghost) {
    QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    const double s = px;
    const double inset = qMax(0.5, s * 0.04);
    const QRectF r(inset, inset, s - 2 * inset, s - 2 * inset);
    const double rad = s * m.radius;
    QPainterPath shape; shape.addRoundedRect(r, rad, rad);
    if (ghost) {
        p.fillPath(shape, withA(base, 0.16));
        p.setPen(QPen(withA(base.lighter(130), 0.85), qMax(1.0, s * 0.07)));
        p.drawPath(shape);
        p.setPen(QPen(withA(Qt::white, 0.25), qMax(1.0, s * 0.03)));
        const double g = s * 0.14;
        p.drawRoundedRect(r.adjusted(g, g, -g, -g), rad * 0.6, rad * 0.6);
        return img;
    }
    p.setClipPath(shape);
    // body: vertical gradient
    QLinearGradient body(r.topLeft(), r.bottomLeft());
    body.setColorAt(0, mix(base, Qt::white, m.faceGradient * 0.6));
    body.setColorAt(0.55, base);
    body.setColorAt(1, mix(base, Qt::black, m.faceGradient));
    p.fillRect(r, body);
    // bevels (trapezoids)
    const double b = s * m.bevel;
    const QPointF tl = r.topLeft(), tr = r.topRight(), bl = r.bottomLeft(), br = r.bottomRight();
    const QPointF itl = tl + QPointF(b, b), itr = tr + QPointF(-b, b), ibl = bl + QPointF(b, -b), ibr = br + QPointF(-b, -b);
    auto poly = [&](std::initializer_list<QPointF> pts, const QColor& c) { p.setPen(Qt::NoPen); p.setBrush(c); p.drawPolygon(QPolygonF(pts)); };
    poly({tl, tr, itr, itl}, withA(Qt::white, m.bevelLight * 0.55));
    poly({tl, itl, ibl, bl}, withA(Qt::white, m.bevelLight * 0.3));
    poly({bl, ibl, ibr, br}, withA(Qt::black, m.bevelShade * 0.6));
    poly({tr, br, ibr, itr}, withA(Qt::black, m.bevelShade * 0.4));
    // inner face
    const QRectF face(itl, ibr);
    QRadialGradient fg(face.center() - QPointF(face.width() * 0.15, face.height() * 0.2), face.width() * 0.85);
    fg.setColorAt(0, mix(base, Qt::white, 0.18 + m.faceGradient * 0.2));
    fg.setColorAt(1, mix(base, Qt::black, m.faceGradient * 0.35));
    p.setBrush(fg); p.drawRoundedRect(face, rad * 0.5, rad * 0.5);
    // inner shadow along the face's bottom/right edge
    if (m.innerShadow > 0) {
        QLinearGradient is(face.topLeft(), face.bottomRight());
        is.setColorAt(0.6, withA(Qt::black, 0));
        is.setColorAt(1, withA(Qt::black, m.innerShadow));
        p.setBrush(is); p.drawRoundedRect(face, rad * 0.5, rad * 0.5);
    }
    // gem facets
    if (m.facets > 0) {
        p.setPen(QPen(withA(Qt::white, m.facets), qMax(0.6, s * 0.02)));
        p.drawLine(itl, ibr); p.drawLine(itr, ibl);
        p.setPen(QPen(withA(Qt::black, m.facets * 0.6), qMax(0.6, s * 0.02)));
        p.drawLine(QPointF(face.center().x(), face.top()), QPointF(face.center().x(), face.bottom()));
    }
    // brushed metal bands
    if (m.metal > 0) {
        for (int i = 0; i < 6; ++i) {
            const double y = face.top() + face.height() * (i + 0.5) / 6;
            p.setPen(QPen(withA(i % 2 ? Qt::white : Qt::black, m.metal * 0.25), qMax(0.5, s * 0.015)));
            p.drawLine(QPointF(face.left(), y), QPointF(face.right(), y));
        }
    }
    // ceramic speckle (deterministic)
    if (m.noise > 0) {
        QRandomGenerator rng(quint32(base.rgb()) ^ quint32(px));
        p.setPen(Qt::NoPen);
        for (int i = 0; i < px; ++i) {
            p.setBrush(withA(rng.bounded(2) ? Qt::white : Qt::black, m.noise));
            const double d = qMax(0.6, s * 0.03);
            p.drawEllipse(QPointF(face.left() + rng.generateDouble() * face.width(), face.top() + rng.generateDouble() * face.height()), d, d);
        }
    }
    // diagonal sheen
    if (m.sheen > 0) {
        QLinearGradient sh(r.topLeft(), r.bottomRight());
        sh.setColorAt(0.0, withA(Qt::white, 0));
        sh.setColorAt(0.32, withA(Qt::white, 0));
        sh.setColorAt(0.40, withA(Qt::white, m.sheen));
        sh.setColorAt(0.50, withA(Qt::white, 0));
        sh.setColorAt(1.0, withA(Qt::white, 0));
        p.setBrush(sh); p.drawRect(r);
    }
    // specular highlight
    QRadialGradient spec(QPointF(r.left() + s * 0.3, r.top() + s * 0.26), s * 0.3);
    spec.setColorAt(0, withA(Qt::white, m.specular));
    spec.setColorAt(1, withA(Qt::white, 0));
    p.setBrush(spec); p.drawEllipse(QPointF(r.left() + s * 0.3, r.top() + s * 0.26), s * 0.3, s * 0.18);
    // rim light + outer edge
    p.setClipping(false);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(withA(Qt::white, m.rim), qMax(0.6, s * 0.035)));
    p.drawRoundedRect(r.adjusted(s * 0.03, s * 0.03, -s * 0.03, -s * 0.03), rad * 0.9, rad * 0.9);
    p.setPen(QPen(withA(mix(base, Qt::black, 0.55), 0.9), qMax(0.6, s * 0.03)));
    p.drawPath(shape);
    return img;
}

#pragma once
#include <QColor>
#include <QHash>
#include <QImage>
#include <QString>

// Premium block rendering: data-driven materials rendered once per (material, color, pixel size)
// into cached tiles (QPainter at device pixel ratio), then blitted. Keeps 60 FPS on mobile because
// per-frame cost is one drawImage per cell.
struct BlockMaterial {
    QString id;
    double radius = 0.12;      // corner radius (fraction of tile)
    double bevel = 0.14;       // bevel width (fraction)
    double bevelLight = 0.55;  // top/left bevel brighten
    double bevelShade = 0.45;  // bottom/right bevel darken
    double faceGradient = 0.25;// top->bottom face gradient strength
    double specular = 0.55;    // highlight ellipse alpha
    double sheen = 0.0;        // diagonal glass/gem sheen alpha
    double innerShadow = 0.35; // inset shadow alpha
    double rim = 0.35;         // inner rim light alpha
    double facets = 0.0;       // gem facet lines alpha
    double noise = 0.0;        // ceramic speckle alpha
    double metal = 0.0;        // brushed metal band strength
};

class BlockMaterials {
public:
    static const BlockMaterial& forTheme(const QString& theme);   // neon->neon_glass, crystal->crystal_gem, pastel/colorblind->matte_ceramic, mono/metal->metal
    static const QList<BlockMaterial>& all();
    static QColor color(const QString& theme, int type);          // 0 empty .. 8 garbage
    static QColor fieldColor(const QString& theme);
    // cached tile; ghost = translucent outline variant
    static const QImage& tile(const BlockMaterial& m, const QColor& c, int px, bool ghost);
    static QImage render(const BlockMaterial& m, const QColor& c, int px, bool ghost);
    static void clearCache();
};

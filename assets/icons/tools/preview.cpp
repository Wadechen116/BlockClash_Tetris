#include <QGuiApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QPainter>
#include <QSvgRenderer>
#include <cstdio>

static QImage render(QSvgRenderer& svg, int size) {
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    svg.render(&painter, QRectF(0, 0, size, size));
    return image;
}

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    if (argc != 3) { std::fprintf(stderr, "Usage: icon_preview <icons-directory> <output-directory>\n"); return 2; }
    const QDir icons(QString::fromLocal8Bit(argv[1]));
    QDir output(QString::fromLocal8Bit(argv[2]));
    if (!QDir().mkpath(output.absolutePath())) return 2;
    const auto files = icons.entryList({QStringLiteral("*.svg")}, QDir::Files, QDir::Name);
    if (files.isEmpty()) return 2;
    constexpr int cols = 8, tileW = 184, tileH = 116, header = 60;
    QImage sheet(cols * tileW, ((files.size() + cols - 1) / cols) * tileH + header, QImage::Format_ARGB32_Premultiplied);
    sheet.fill(QColor("#090f1e"));
    QPainter canvas(&sheet);
    canvas.setRenderHint(QPainter::Antialiasing);
    canvas.setFont(QFont(QStringLiteral("Segoe UI"), 12));
    canvas.setPen(QColor("#e3f2ff"));
    canvas.drawText(16, 26, QStringLiteral("Tetris original icons / Qt %1 / alpha tint / 16, 24, 32 px").arg(qVersion()));
    canvas.setFont(QFont(QStringLiteral("Segoe UI"), 9));
    QJsonArray results;
    QMap<QString, QByteArray> masks;
    int failures = 0;
    for (int i = 0; i < files.size(); ++i) {
        const QString file = files[i], name = file.chopped(4);
        QSvgRenderer svg(icons.absoluteFilePath(file));
        bool valid = svg.isValid() && svg.viewBoxF() == QRectF(0, 0, 24, 24);
        const QImage large = render(svg, 96);
        int left = 96, top = 96, right = -1, bottom = -1, ink = 0;
        for (int y = 0; y < 96; ++y) for (int x = 0; x < 96; ++x) {
            if (qAlpha(large.pixel(x, y)) == 0) continue;
            left = qMin(left, x); top = qMin(top, y); right = qMax(right, x); bottom = qMax(bottom, y); ++ink;
        }
        valid = valid && ink > 0 && left > 0 && top > 0 && right < 95 && bottom < 95;
        masks.insert(name, QCryptographicHash::hash(QByteArray(reinterpret_cast<const char*>(large.constBits()), large.sizeInBytes()), QCryptographicHash::Sha256));
        const int x = (i % cols) * tileW, y = (i / cols) * tileH + header;
        canvas.fillRect(x + 4, y + 3, tileW - 8, tileH - 6, QColor("#141e33"));
        canvas.setPen(QColor(valid ? "#c6d5eb" : "#ff7a90"));
        canvas.drawText(x + 12, y + 23, name);
        int slot = 0;
        for (int size : {16, 24, 32}) {
            QImage sample = render(svg, size);
            int pixels = 0;
            for (int sy = 0; sy < size; ++sy) for (int sx = 0; sx < size; ++sx) if (qAlpha(sample.pixel(sx, sy))) ++pixels;
            valid = valid && pixels > 10;
            {
                QPainter tint(&sample);
                tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
                tint.fillRect(sample.rect(), QColor("#42def5"));
            }
            const int cx = x + 32 + slot++ * 56;
            canvas.drawImage(cx - size / 2, y + 62 - size / 2, sample);
            canvas.setPen(QColor("#8fa5c5"));
            canvas.drawText(QRect(cx - 18, y + 88, 36, 18), Qt::AlignCenter, QString::number(size));
        }
        if (!valid) ++failures;
        results.append(QJsonObject{{"file", file}, {"valid", valid}, {"inkPixels96", ink},
            {"bounds96", QJsonArray{left, top, right, bottom}}});
    }
    // Confusable controls must differ in geometry rather than only in a tint or translation.
    for (const auto& pair : {qMakePair(QString("soft_drop"), QString("hard_drop")),
                            qMakePair(QString("rotate_cw"), QString("rotate_ccw")),
                            qMakePair(QString("rotate_cw"), QString("retry")),
                            qMakePair(QString("sound_on"), QString("sound_off")),
                            qMakePair(QString("music_on"), QString("music_off")),
                            qMakePair(QString("vibration"), QString("vibration_off"))}) {
        if (!masks.contains(pair.first) || !masks.contains(pair.second) || masks[pair.first] == masks[pair.second]) ++failures;
    }
    canvas.end();
    if (!sheet.save(output.filePath(QStringLiteral("contact-sheet.png")))) return 2;
    QFile report(output.filePath(QStringLiteral("validation.json")));
    if (!report.open(QIODevice::WriteOnly)) return 2;
    report.write(QJsonDocument(QJsonObject{{"qtVersion", qVersion()}, {"files", files.size()},
        {"sizes", QJsonArray{16, 24, 32}}, {"failures", failures}, {"results", results}}).toJson());
    std::printf("Qt %s: %d SVG icons rendered at 16/24/32 px; %d failures.\n", qVersion(), int(files.size()), failures);
    return failures ? 1 : 0;
}

#include "Metrics.h"

namespace bcs {

void Histogram::observe(double s) {
    ++count;
    sum += s;
    for (size_t i = 0; i < kBounds.size(); ++i)
        if (s <= kBounds[i]) ++buckets[i];
}

void Histogram::render(QByteArray& out, const char* name, const char* help) const {
    out += QByteArray("# HELP ") + name + ' ' + help + "\n# TYPE " + name + " histogram\n";
    for (size_t i = 0; i < kBounds.size(); ++i)
        out += QByteArray(name) + "_bucket{le=\"" + QByteArray::number(kBounds[i]) + "\"} " + QByteArray::number(buckets[i]) + '\n';
    out += QByteArray(name) + "_bucket{le=\"+Inf\"} " + QByteArray::number(count) + '\n';
    out += QByteArray(name) + "_sum " + QByteArray::number(sum, 'g', 12) + '\n';
    out += QByteArray(name) + "_count " + QByteArray::number(count) + '\n';
}

QByteArray renderGauge(const char* name, const char* help, double v) {
    return QByteArray("# HELP ") + name + ' ' + help + "\n# TYPE " + name + " gauge\n" + name + ' ' +
           QByteArray::number(v, 'g', 15) + '\n';
}
QByteArray renderCounter(const char* name, const char* help, double v) {
    return QByteArray("# HELP ") + name + ' ' + help + "\n# TYPE " + name + " counter\n" + name + ' ' +
           QByteArray::number(v, 'g', 15) + '\n';
}

}  // namespace bcs

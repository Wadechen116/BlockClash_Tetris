#include "Glicko2.h"
#include <algorithm>
#include <cmath>

namespace bcs {
namespace {
constexpr double kScale = 173.7178;
constexpr double kPi = 3.14159265358979323846;
constexpr double kEpsilon = 0.000001;

double g(double phi) { return 1.0 / std::sqrt(1.0 + 3.0 * phi * phi / (kPi * kPi)); }
double E(double mu, double muj, double phij) { return 1.0 / (1.0 + std::exp(-g(phij) * (mu - muj))); }
}  // namespace

Glicko2Rating glicko2Update(const Glicko2Rating& p, const std::vector<Glicko2Game>& games, double tau) {
    const double mu = (p.rating - 1500.0) / kScale;
    const double phi = p.rd / kScale;
    const double sigma = p.vol;
    Glicko2Rating out = p;
    if (games.empty()) {
        out.rd = std::min(kMaxRd, std::sqrt(phi * phi + sigma * sigma) * kScale);
        return out;
    }
    // Step 3: estimated variance v; Step 4: improvement delta.
    double vInv = 0.0, deltaSum = 0.0;
    for (const auto& gm : games) {
        const double muj = (gm.opponentRating - 1500.0) / kScale;
        const double phij = gm.opponentRd / kScale;
        const double e = E(mu, muj, phij);
        const double gj = g(phij);
        vInv += gj * gj * e * (1.0 - e);
        deltaSum += gj * (gm.score - e);
    }
    const double v = 1.0 / vInv;
    const double delta = v * deltaSum;
    // Step 5: new volatility (Illinois algorithm).
    const double a = std::log(sigma * sigma);
    auto f = [&](double x) {
        const double ex = std::exp(x);
        const double num = ex * (delta * delta - phi * phi - v - ex);
        const double den = 2.0 * std::pow(phi * phi + v + ex, 2.0);
        return num / den - (x - a) / (tau * tau);
    };
    double A = a, B;
    if (delta * delta > phi * phi + v) {
        B = std::log(delta * delta - phi * phi - v);
    } else {
        int k = 1;
        while (f(a - k * tau) < 0.0 && k < 1000) ++k;
        B = a - k * tau;
    }
    double fA = f(A), fB = f(B);
    for (int iter = 0; std::fabs(B - A) > kEpsilon && iter < 1000; ++iter) {
        const double C = A + (A - B) * fA / (fB - fA);
        const double fC = f(C);
        if (fC * fB <= 0.0) { A = B; fA = fB; }
        else { fA /= 2.0; }
        B = C; fB = fC;
    }
    const double sigmaNew = std::exp(A / 2.0);
    // Step 6/7: new phi and mu.
    const double phiStar = std::sqrt(phi * phi + sigmaNew * sigmaNew);
    const double phiNew = 1.0 / std::sqrt(1.0 / (phiStar * phiStar) + 1.0 / v);
    const double muNew = mu + phiNew * phiNew * deltaSum;
    out.rating = kScale * muNew + 1500.0;
    out.rd = std::clamp(kScale * phiNew, kMinRd, kMaxRd);
    out.vol = sigmaNew;
    return out;
}

Glicko2Rating glicko2TeamUpdate(const Glicko2Rating& player, const std::vector<Glicko2Rating>& enemies,
                                double teamScore, double tau) {
    if (enemies.empty()) return glicko2Update(player, {}, tau);
    double r = 0, rd2 = 0;
    for (const auto& e : enemies) { r += e.rating; rd2 += e.rd * e.rd; }
    r /= static_cast<double>(enemies.size());
    const double rd = std::sqrt(rd2 / static_cast<double>(enemies.size()));
    return glicko2Update(player, {{r, rd, teamScore}}, tau);
}

QString rankTier(double r) {
    if (r < 1200) return QStringLiteral("Bronze");
    if (r < 1400) return QStringLiteral("Silver");
    if (r < 1600) return QStringLiteral("Gold");
    if (r < 1800) return QStringLiteral("Platinum");
    if (r < 2000) return QStringLiteral("Diamond");
    return QStringLiteral("Master");
}

}  // namespace bcs

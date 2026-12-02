// Glicko-2 rating system (Mark Glickman, "Example of the Glicko-2 system", 2013).
#pragma once
#include <QString>
#include <vector>

namespace bcs {

struct Glicko2Rating {
    double rating = 1500.0;
    double rd = 350.0;
    double vol = 0.06;
};

struct Glicko2Game {
    double opponentRating;
    double opponentRd;
    double score;  // 1 win, 0.5 draw, 0 loss
};

// One rating-period update. tau constrains volatility change (0.3..1.2; 0.5 default).
// With no games only RD grows (step 6 of the paper).
Glicko2Rating glicko2Update(const Glicko2Rating& player, const std::vector<Glicko2Game>& games,
                            double tau = 0.5);

// Team match: each player is rated against one composite opponent = enemy team average
// rating with RD = sqrt(mean(RD^2)). teamScore is 1/0.5/0 for the player's team.
Glicko2Rating glicko2TeamUpdate(const Glicko2Rating& player, const std::vector<Glicko2Rating>& enemies,
                                double teamScore, double tau = 0.5);

constexpr double kMinRd = 30.0;
constexpr double kMaxRd = 350.0;

QString rankTier(double rating);  // Bronze/Silver/Gold/Platinum/Diamond/Master

}  // namespace bcs

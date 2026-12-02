// Token bucket rate limiter (time injected for testability).
#pragma once
#include <QtGlobal>
#include <algorithm>

namespace bcs {

class TokenBucket {
public:
    TokenBucket(double capacity = 1, double refillPerSec = 1) { configure(capacity, refillPerSec); }
    void configure(double capacity, double refillPerSec) {
        cap_ = capacity; rate_ = refillPerSec; tokens_ = capacity; last_ = -1;
    }
    bool take(qint64 nowMs, double cost = 1.0) {
        if (last_ < 0) last_ = nowMs;
        if (nowMs > last_) {
            tokens_ = std::min(cap_, tokens_ + (nowMs - last_) * rate_ / 1000.0);
            last_ = nowMs;
        }
        if (tokens_ + 1e-9 < cost) return false;
        tokens_ -= cost;
        return true;
    }
    double tokens() const { return tokens_; }
private:
    double cap_ = 1, rate_ = 1, tokens_ = 1;
    qint64 last_ = -1;
};

}  // namespace bcs

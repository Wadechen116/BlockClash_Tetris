// Per-player authoritative input queue keyed by frame.
// Rules: keys must be a valid InputBits mask; frame numbers strictly increase per player;
// frames already simulated are never rewritten (late input is applied at the next simulated
// frame, counted as late); frames more than `window` ahead are rejected; rate capped.
#pragma once
#include "RateLimiter.h"
#include <cstdint>
#include <map>

namespace bcs {

class InputBuffer {
public:
    enum class Result { Accepted, AcceptedLate, RejectFuture, RejectRewrite, RejectBadKeys, RejectRate };
    static constexpr uint16_t kValidMask = 0xFF;  // InLeft..InHold

    void configure(int windowFrames, int maxPerSec) {
        window_ = windowFrames;
        bucket_.configure(maxPerSec / 2.0 + 10, maxPerSec);
    }
    // nextFrame = the frame the server will simulate next.
    Result submit(qint64 frame, qint64 keys, qint64 nextFrame, qint64 nowMs);
    // Keys held during `frame` (consumes queued entries <= frame; held state persists).
    uint16_t keysFor(qint64 frame);
    void clearHeld() { held_ = 0; queue_.clear(); }

    qint64 late() const { return late_; }
    qint64 rejected() const { return rejected_; }

private:
    std::map<qint64, uint16_t> queue_;
    uint16_t held_ = 0;
    qint64 lastSubmitted_ = -1;
    int window_ = 120;
    TokenBucket bucket_{40, 60};
    qint64 late_ = 0, rejected_ = 0;
};

}  // namespace bcs

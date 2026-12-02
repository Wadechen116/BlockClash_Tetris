#include "InputBuffer.h"

namespace bcs {

InputBuffer::Result InputBuffer::submit(qint64 frame, qint64 keys, qint64 nextFrame, qint64 nowMs) {
    if (keys < 0 || (keys & ~qint64(kValidMask)) != 0) { ++rejected_; return Result::RejectBadKeys; }
    if (frame > nextFrame + window_) { ++rejected_; return Result::RejectFuture; }
    if (frame <= lastSubmitted_) { ++rejected_; return Result::RejectRewrite; }
    if (!bucket_.take(nowMs)) { ++rejected_; return Result::RejectRate; }
    lastSubmitted_ = frame;
    if (frame < nextFrame) {
        ++late_;
        queue_[nextFrame] = static_cast<uint16_t>(keys);  // never touches simulated frames
        return Result::AcceptedLate;
    }
    queue_[frame] = static_cast<uint16_t>(keys);
    return Result::Accepted;
}

uint16_t InputBuffer::keysFor(qint64 frame) {
    auto it = queue_.begin();
    while (it != queue_.end() && it->first <= frame) {
        held_ = it->second;
        it = queue_.erase(it);
    }
    return held_;
}

}  // namespace bcs

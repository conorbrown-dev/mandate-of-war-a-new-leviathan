#include "mow/net/loopback.hpp"

#include <utility>

namespace mow::net {

LoopbackLink::LoopbackLink() {
    for (int side = 0; side < 2; ++side) {
        ends_[static_cast<std::size_t>(side)].link_ = this;
        ends_[static_cast<std::size_t>(side)].side_ = side;
    }
}

void LoopbackLink::set_delay(int from_side, DelayPolicy policy) {
    delays_[static_cast<std::size_t>(from_side & 1)] = std::move(policy);
}

bool LoopbackLink::send_from(int side, std::span<const std::uint8_t> message) {
    if (closed_) return false;
    const auto from = static_cast<std::size_t>(side);
    const std::uint64_t index = sent_count_[from]++;
    const std::uint32_t delay = delays_[from] ? delays_[from](index, message) : 0u;
    Parcel parcel;
    parcel.held = delay == kHold;
    parcel.due = now_ + (parcel.held ? 0u : delay);
    parcel.sequence = index;
    parcel.bytes.assign(message.begin(), message.end());
    sent_by_[from].push_back(std::move(parcel));
    return true;
}

bool LoopbackLink::receive_at(int side, std::vector<std::uint8_t>& message) {
    auto& waiting = sent_by_[static_cast<std::size_t>(1 - side)];
    auto next = waiting.end();
    for (auto it = waiting.begin(); it != waiting.end(); ++it) {
        if (it->held || it->due > now_) continue;
        if (next == waiting.end() || it->due < next->due ||
            (it->due == next->due && it->sequence < next->sequence)) {
            next = it;
        }
    }
    if (next == waiting.end()) return false;
    message = std::move(next->bytes);
    waiting.erase(next);
    return true;
}

void LoopbackLink::release_held(int from_side) {
    for (Parcel& parcel : sent_by_[static_cast<std::size_t>(from_side & 1)]) {
        if (!parcel.held) continue;
        parcel.held = false;
        parcel.due = now_;
    }
}

std::size_t LoopbackLink::in_flight(int from_side) const {
    return sent_by_[static_cast<std::size_t>(from_side & 1)].size();
}

void LoopbackLink::close() {
    if (closed_) return;
    closed_ = true;
    for (auto& waiting : sent_by_) {
        std::erase_if(waiting, [this](const Parcel& parcel) { return parcel.held || parcel.due > now_; });
    }
}

}  // namespace mow::net

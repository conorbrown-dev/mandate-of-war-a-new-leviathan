#pragma once
// Two Transport ends joined in memory, for tests and local tools. Time is a
// counter the caller moves with advance(), never a clock, so a run with delayed
// and reordered delivery repeats exactly.
//
// A message sent at time t with delay d can be received from time t + d on.
// Among the messages that are due, receive() hands out the one with the earliest
// due time, then the one sent first. So unequal delays reorder messages.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include "mow/net/transport.hpp"

namespace mow::net {

class LoopbackLink {
public:
    // The delay in time units for the `index`th message (from 0) sent by one side.
    using DelayPolicy = std::function<std::uint32_t(std::uint64_t index, std::span<const std::uint8_t> message)>;
    // A delay that means "not until release_held()".
    static constexpr std::uint32_t kHold = 0xFFFFFFFFu;

    LoopbackLink();
    LoopbackLink(const LoopbackLink&) = delete;
    LoopbackLink& operator=(const LoopbackLink&) = delete;

    // side is 0 or 1. What end(0) sends, end(1) receives, and the other way round.
    Transport& end(int side) { return ends_[static_cast<std::size_t>(side & 1)]; }
    // For the messages `from_side` sends. With no policy they arrive at once.
    void set_delay(int from_side, DelayPolicy policy);
    void advance(std::uint32_t units = 1) { now_ += units; }
    // Every message `from_side` sent that is being held becomes due now.
    void release_held(int from_side);
    // Messages sent by `from_side` that the other end has not received yet.
    std::size_t in_flight(int from_side) const;
    // Closes both ends. Messages already due can still be received; the rest are lost.
    void close();

private:
    struct Parcel {
        std::uint64_t due = 0;
        std::uint64_t sequence = 0;
        bool held = false;
        std::vector<std::uint8_t> bytes;
    };

    class End final : public Transport {
    public:
        LinkState state() const override { return link_->closed_ ? LinkState::Closed : LinkState::Connected; }
        bool send(std::span<const std::uint8_t> message) override { return link_->send_from(side_, message); }
        bool receive(std::vector<std::uint8_t>& message) override { return link_->receive_at(side_, message); }
        void close() override { link_->close(); }

        LoopbackLink* link_ = nullptr;
        int side_ = 0;
    };

    bool send_from(int side, std::span<const std::uint8_t> message);
    bool receive_at(int side, std::vector<std::uint8_t>& message);

    std::array<End, 2> ends_{};
    std::array<DelayPolicy, 2> delays_{};
    std::array<std::vector<Parcel>, 2> sent_by_{};  // waiting messages, by sender
    std::array<std::uint64_t, 2> sent_count_{};
    std::uint64_t now_ = 0;
    bool closed_ = false;
};

}  // namespace mow::net

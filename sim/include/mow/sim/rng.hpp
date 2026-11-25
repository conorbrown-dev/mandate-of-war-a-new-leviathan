#pragma once
// PCG32 (XSH-RR 64/32), the project's only random number generator.
// Reference: M. E. O'Neill, "PCG: A Family of Simple Fast Space-Efficient
// Statistically Good Algorithms for Random Number Generation". The standard
// library's distributions differ between implementations and are banned.
// The two words of state are part of the saved and hashed simulation state.
#include <cstdint>

namespace mow::sim {

class Pcg32 {
public:
    constexpr Pcg32() noexcept { seed(0, 0); }
    constexpr Pcg32(std::uint64_t seed_value, std::uint64_t stream) noexcept { seed(seed_value, stream); }

    constexpr void seed(std::uint64_t seed_value, std::uint64_t stream) noexcept {
        state_ = 0;
        inc_ = (stream << 1u) | 1u;
        next();
        state_ += seed_value;
        next();
    }

    constexpr std::uint32_t next() noexcept {
        const std::uint64_t old = state_;
        state_ = old * 6364136223846793005ULL + inc_;
        const std::uint32_t xorshifted = static_cast<std::uint32_t>(((old >> 18u) ^ old) >> 27u);
        const std::uint32_t rot = static_cast<std::uint32_t>(old >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31u));
    }

    // Uniform in [0, bound) with no modulo bias. bound == 0 returns 0.
    constexpr std::uint32_t bounded(std::uint32_t bound) noexcept {
        if (bound == 0) return 0;
        const std::uint32_t threshold = (0u - bound) % bound;
        for (;;) {
            const std::uint32_t r = next();
            if (r >= threshold) return r % bound;
        }
    }

    constexpr std::uint64_t state() const noexcept { return state_; }
    constexpr std::uint64_t increment() const noexcept { return inc_; }
    constexpr void restore(std::uint64_t state, std::uint64_t inc) noexcept {
        state_ = state;
        inc_ = inc | 1u;  // the increment must be odd
    }

private:
    std::uint64_t state_ = 0;
    std::uint64_t inc_ = 1;
};

}  // namespace mow::sim

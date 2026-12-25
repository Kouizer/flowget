#ifndef FLOWGET_TEST_SEEDED_RNG_H
#define FLOWGET_TEST_SEEDED_RNG_H

#include <cstdint>

namespace flowget::test {

// Deterministic xorshift64: a failing seed can always be replayed exactly.
class SeededRng {
public:
    explicit SeededRng(std::uint64_t seed)
        : state_(seed == 0 ? 0x9E3779B97F4A7C15ULL : seed) {}

    std::uint64_t next() {
        state_ ^= state_ << 13U;
        state_ ^= state_ >> 7U;
        state_ ^= state_ << 17U;
        return state_;
    }

    // Inclusive bounds.
    int range(int low, int high) {
        const auto span = static_cast<std::uint64_t>(high - low + 1);
        return low + static_cast<int>(next() % span);
    }

    [[nodiscard]] std::size_t index(std::size_t size) {
        return size == 0 ? 0 : static_cast<std::size_t>(next() % static_cast<std::uint64_t>(size));
    }

private:
    std::uint64_t state_;
};

} // namespace flowget::test

#endif /* FLOWGET_TEST_SEEDED_RNG_H */

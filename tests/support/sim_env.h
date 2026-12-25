#ifndef FLOWGET_TEST_SIM_ENV_H
#define FLOWGET_TEST_SIM_ENV_H

#include <algorithm>
#include <cstdlib>
#include <string>

namespace flowget::test {

inline std::string simulation_seed_env() {
#ifdef _WIN32
    char* buffer = nullptr;
    std::size_t size = 0;
    if (::_dupenv_s(&buffer, &size, "FLOWGET_SIM_SEEDS") != 0 || buffer == nullptr) {
        return {};
    }
    std::string value(buffer);
    std::free(buffer);
    return value;
#else
    const char* value = std::getenv("FLOWGET_SIM_SEEDS");
    return value == nullptr ? std::string{} : std::string{value};
#endif
}

// Seed count for the simulation/crash-property tests: small by default (CI and normal ctest runs),
// raised locally with FLOWGET_SIM_SEEDS=50 for the gate. Invalid values fall back to the default.
inline int simulation_seed_count() {
    constexpr int kDefaultSeeds = 1;
    const std::string raw = simulation_seed_env();
    if (raw.empty()) {
        return kDefaultSeeds;
    }
    char* end = nullptr;
    const long parsed = std::strtol(raw.c_str(), &end, 10);
    if (end == raw.c_str() || *end != '\0' || parsed < 1) {
        return kDefaultSeeds;
    }
    return static_cast<int>(std::min<long>(parsed, 1000));
}

} // namespace flowget::test

#endif /* FLOWGET_TEST_SIM_ENV_H */

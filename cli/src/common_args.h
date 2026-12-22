#ifndef FLOWGET_CLI_COMMON_ARGS_H
#define FLOWGET_CLI_COMMON_ARGS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace flowget::cli {

// Options shared by `get` and `queue add` (S9f1): identical spellings, validation rules and
// last-occurrence-wins behaviour. The parser handlers live in common_args.cpp so neither command
// duplicates them.
enum class CommonFlagId {
    connections,
    rate_limit,
    sha256,
    user_agent,
    header,
    referer,
    cookie,
    proxy,
};

struct CommonFlagName {
    std::string_view spelling;
    CommonFlagId id;
};

// Parse-side view: one row per accepted spelling (aliases repeat the id).
inline constexpr std::array<CommonFlagName, 9> kCommonFlagNames = {{
    {"--connections", CommonFlagId::connections},
    {"--rate-limit", CommonFlagId::rate_limit},
    {"--sha256", CommonFlagId::sha256},
    {"--user-agent", CommonFlagId::user_agent},
    {"-H", CommonFlagId::header},
    {"--header", CommonFlagId::header},
    {"--referer", CommonFlagId::referer},
    {"--cookie", CommonFlagId::cookie},
    {"--proxy", CommonFlagId::proxy},
}};

[[nodiscard]] constexpr std::optional<CommonFlagId> lookup_common_flag(std::string_view arg) {
    for (const CommonFlagName& candidate : kCommonFlagNames) {
        if (candidate.spelling == arg) {
            return candidate.id;
        }
    }
    return std::nullopt;
}

// Values collected from the shared options. An absent optional means the user did not pass that
// option, so callers that store job options can leave the field unset (the job then follows the
// global setting or the built-in default).
struct CommonOptionValues {
    std::optional<int> connections;
    std::optional<std::uint64_t> rate_limit_bps;
    std::optional<std::string> expected_sha256;
    std::optional<std::string> user_agent;
    std::optional<std::string> proxy;
    std::map<std::string, std::string> headers;
};

// Parses the shared option token at args[index] whose spelling is `arg` (already resolved to `id`).
// On success advances `index` past the consumed value token (if the flag takes one) and returns
// true. On failure returns false and fills `error` with the user-facing message.
bool parse_common_flag(std::span<const std::string> args,
                       std::size_t& index,
                       std::string_view arg,
                       CommonFlagId id,
                       CommonOptionValues& values,
                       std::string& error);

} // namespace flowget::cli

#endif /* FLOWGET_CLI_COMMON_ARGS_H */

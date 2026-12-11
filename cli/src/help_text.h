#ifndef FLOWGET_CLI_HELP_TEXT_H
#define FLOWGET_CLI_HELP_TEXT_H

#include <array>
#include <string>
#include <string_view>

namespace flowget::cli {

// One source of truth for `get --help` / `probe --help`. The arrays list exactly the spellings the
// argument parsers accept (plus -h/--help); the renderer below turns them into the aligned text,
// and the unit tests compare the same table against the parser's known flags.
struct FlagHelp {
    std::string_view spelling;
    std::string_view description;
};

inline constexpr std::array<FlagHelp, 9> kGetFlags = {{
    {"-o, --output <file>", "Destination path (UTF-8)"},
    {"--connections <n>",
     "Concurrent connections, 1-64 (default: 8); 1 skips probing and downloads over "
     "a single stream"},
    {"--no-resume", "Ignore a .flowget sidecar and download from zero"},
    {"--no-dynamic-split", "Disable dynamic segment splitting (debugging/A-B only)"},
    {"--rate-limit <rate>",
     "Cap the total download speed: bytes/s, or with a K, M or G suffix (1024-based, "
     "e.g. 512K, 2M); 0 means unlimited (default)"},
    {"--user-agent <ua>", "User-Agent header (default: FlowGet/0.1.0)"},
    {"--header \"Name: v\"", "Extra request header; repeatable"},
    {"--sha256 <hex>",
     "Verify the finished file against this SHA-256 (64 hex digits); a mismatch exits with "
     "code 3"},
    {"-h, --help", "Print this help and exit"},
}};

inline constexpr std::array<FlagHelp, 3> kProbeFlags = {{
    {"--user-agent <ua>", "User-Agent header (default: FlowGet/0.1.0)"},
    {"--header \"Name: v\"", "Extra request header; repeatable"},
    {"-h, --help", "Print this help and exit"},
}};

// Both texts end with a newline. `program_name` is the argv[0] basename-ish label the top-level
// usage already prints ("flowget-cli").
std::string get_help_text(std::string_view program_name);
std::string probe_help_text(std::string_view program_name);

} // namespace flowget::cli

#endif /* FLOWGET_CLI_HELP_TEXT_H */

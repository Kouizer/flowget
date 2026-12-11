#ifndef FLOWGET_CLI_GET_ARGS_H
#define FLOWGET_CLI_GET_ARGS_H

#include <flowget/download.h>

#include <string>
#include <vector>

namespace flowget::cli {

struct GetArgs {
    std::string url;
    flowget::DownloadOptions options;
    // stderr diagnostics requested with --verbose (S8d).
    bool verbose = false;
};

// Result of parsing `flowget-cli get ...`. On failure `error` holds the user-facing message and
// the caller prints the short usage block when `show_usage` is true; the exit code is always 2.
struct GetParseResult {
    bool ok = false;
    bool help = false;
    bool show_usage = false;
    std::string error;
    GetArgs args;
};

// Parses the argv-style token list of the whole process (index 0 is the program, index 1 the
// command). Only the words after `get` are interpreted. The rules are exactly the pre-S8a inline
// loop's rules: the last occurrence of a repeatable value wins, `--` is not special (it is an
// unknown option), and only one positional URL is accepted.
GetParseResult parse_get_args(const std::vector<std::string>& args);

} // namespace flowget::cli

#endif /* FLOWGET_CLI_GET_ARGS_H */

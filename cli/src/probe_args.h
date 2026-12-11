#ifndef FLOWGET_CLI_PROBE_ARGS_H
#define FLOWGET_CLI_PROBE_ARGS_H

#include <flowget/probe.h>

#include <string>
#include <vector>

namespace flowget::cli {

struct ProbeArgs {
    std::string url;
    flowget::ProbeOptions options;
    // stderr diagnostics requested with --verbose (S8d).
    bool verbose = false;
};

// Same contract as GetParseResult: parse failures are usage errors (exit code 2), and `show_usage`
// says whether the caller should also print the short usage block.
struct ProbeParseResult {
    bool ok = false;
    bool help = false;
    bool show_usage = false;
    std::string error;
    ProbeArgs args;
};

// Parses the argv-style token list of the whole process; only the words after `probe` are
// interpreted. Behaviour matches the pre-S8a inline loop, including the treatment of `--`.
ProbeParseResult parse_probe_args(const std::vector<std::string>& args);

} // namespace flowget::cli

#endif /* FLOWGET_CLI_PROBE_ARGS_H */

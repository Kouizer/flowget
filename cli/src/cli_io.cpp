#include "cli_io.h"

#include <cstdio>
#include <string_view>

namespace flowget::cli {

void print_usage(std::FILE* out) {
    std::fprintf(
        out,
        "Usage: %.*s <command> [options]\n"
        "\n"
        "Commands:\n"
        "  get <url> -o <file>   Download one file (segmented when the server allows it)\n"
        "                        Run '%.*s get --help' for the full option list\n"
        "  probe <url>           Report size, range support and metadata, no download\n"
        "                        Run '%.*s probe --help' for the full option list\n"
        "  queue <command>       Manage the queue database offline (add, list, show, pause,\n"
        "                        resume, cancel, remove) or run queued jobs (run)\n"
        "                        Run '%.*s queue --help' for the full command list\n"
        "  --version, -V         Print version information and exit\n"
        "  --help, -h            Print this help and exit\n"
        "\n"
        "Resume is on by default: a valid sidecar continues the download.\n",
        static_cast<int>(kProgramName.size()),
        kProgramName.data(),
        static_cast<int>(kProgramName.size()),
        kProgramName.data(),
        static_cast<int>(kProgramName.size()),
        kProgramName.data(),
        static_cast<int>(kProgramName.size()),
        kProgramName.data());
}

void print_error(std::string_view message) {
    std::fprintf(stderr,
                 "%.*s: error: %.*s\n",
                 static_cast<int>(kProgramName.size()),
                 kProgramName.data(),
                 static_cast<int>(message.size()),
                 message.data());
}

} // namespace flowget::cli

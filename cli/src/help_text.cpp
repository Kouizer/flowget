#include "help_text.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace flowget::cli {

namespace {

constexpr std::size_t kDescriptionColumn = 26;

void append_flags(std::string& out, const FlagHelp* flags, std::size_t count) {
    for (std::size_t index = 0; index < count; ++index) {
        const FlagHelp& flag = flags[index];
        out += "  ";
        out += flag.spelling;
        // Align the descriptions; a spelling that fills the column wraps to the next line.
        if (2 + flag.spelling.size() + 2 >= kDescriptionColumn) {
            out += '\n';
            out.append(kDescriptionColumn, ' ');
        } else {
            out.append(kDescriptionColumn - 2 - flag.spelling.size(), ' ');
        }
        out += flag.description;
        out += '\n';
    }
}

void append_program(std::string& out, std::string_view program_name, std::string_view tail) {
    out += "Usage: ";
    out += program_name;
    out += tail;
    out += '\n';
}

} // namespace

std::string get_help_text(std::string_view program_name) {
    std::string text;
    append_program(text, program_name, " get <url> -o <file> [options]");
    text += "\n"
            "Download one file. Segmented when the server allows it; a valid .flowget sidecar\n"
            "resumes the download unless --no-resume is given.\n"
            "\n"
            "Options:\n";
    append_flags(text, kGetFlags.data(), kGetFlags.size());
    text += "\n"
            "Exit codes:\n"
            "  0    success\n"
            "  1    download failed (network, HTTP, disk or internal error)\n"
            "  2    usage error\n"
            "  3    checksum mismatch (the file was kept for inspection)\n"
            "  130  interrupted (Ctrl+C); rerun the same command to continue\n"
            "\n"
            "Example:\n";
    text += "  ";
    text += program_name;
    text += " get https://example.org/file.iso -o file.iso --connections 8\n";
    return text;
}

std::string probe_help_text(std::string_view program_name) {
    std::string text;
    append_program(text, program_name, " probe <url> [options]");
    text += "\n"
            "Report size, range support and metadata without downloading the body.\n"
            "\n"
            "Options:\n";
    append_flags(text, kProbeFlags.data(), kProbeFlags.size());
    text += "\n"
            "Exit codes:\n"
            "  0    success\n"
            "  1    probe failed (network or HTTP error)\n"
            "  2    usage error\n"
            "  130  interrupted (Ctrl+C)\n"
            "\n"
            "Example:\n";
    text += "  ";
    text += program_name;
    text += " probe https://example.org/file.iso\n";
    return text;
}

} // namespace flowget::cli

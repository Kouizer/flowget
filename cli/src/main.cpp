#include <flowget/build_info.h>
#include <flowget/download.h>
#include <flowget/downloader.h>
#include <flowget/error.h>
#include <flowget/flowget.h>
#include <flowget/http_client.h>
#include <flowget/instance_lock.h>
#include <flowget/probe.h>
#include <flowget/secret_mask.h>
#include <flowget/segment_planner.h>

#include "console_cancel.h"
#include "exit_code.h"
#include "get_args.h"
#include "help_text.h"
#include "probe_args.h"

#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <cstddef>

#include <windows.h>
#endif

namespace {

constexpr std::string_view kProgramName = "flowget-cli";

void print_usage(std::FILE* out) {
    std::fprintf(out,
                 "Usage: %.*s <command> [options]\n"
                 "\n"
                 "Commands:\n"
                 "  get <url> -o <file>   Download one file (segmented when the server allows it)\n"
                 "                        Run '%.*s get --help' for the full option list\n"
                 "  probe <url>           Report size, range support and metadata, no download\n"
                 "                        Run '%.*s probe --help' for the full option list\n"
                 "  --version, -V         Print version information and exit\n"
                 "  --help, -h            Print this help and exit\n"
                 "\n"
                 "Resume is on by default: a valid sidecar continues the download.\n",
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

void print_progress(const flowget::DownloadProgress& progress) {
    if (progress.total_bytes > 0) {
        std::fprintf(stderr,
                     "\r%" PRId64 " / %" PRId64 " bytes (%.1f%%)",
                     progress.bytes_written,
                     progress.total_bytes,
                     progress.fraction() * 100.0);
    } else {
        std::fprintf(stderr, "\r%" PRId64 " bytes", progress.bytes_written);
    }
    std::fflush(stderr);
}

// --verbose never prints a secret: the sensitive header names are masked through the same core
// helper the error path uses, and libcurl's own CURLOPT_VERBOSE stays off (S8d D3).
std::string masked_header_value(std::string_view name, std::string_view value) {
    return flowget::is_sensitive_header(name) ? std::string{"***"} : std::string{value};
}

void print_request_headers(const std::map<std::string, std::string>& headers) {
    std::fprintf(stderr, "verbose: request headers\n");
    if (headers.empty()) {
        std::fprintf(stderr, "  (none)\n");
        return;
    }
    for (const auto& [name, value] : headers) {
        const std::string masked = masked_header_value(name, value);
        std::fprintf(stderr, "  %s: %s\n", name.c_str(), masked.c_str());
    }
}

const char* proxy_mode(const std::optional<std::string>& proxy) {
    if (!proxy.has_value()) {
        return "environment";
    }
    return proxy->empty() ? "disabled" : "configured";
}

void print_get_options(const flowget::DownloadOptions& options) {
    std::fprintf(stderr,
                 "verbose: connections=%d resume=%s dynamic_split=%s rate_limit=%s sha256=%s "
                 "proxy=%s\n",
                 options.connections,
                 options.resume ? "on" : "off",
                 options.dynamic_split ? "on" : "off",
                 options.rate_limiter && !options.rate_limiter->unlimited() ? "on" : "off",
                 options.expected_sha256.empty() ? "off" : "on",
                 proxy_mode(options.proxy));
    print_request_headers(options.headers);
}

void print_probe_options(const flowget::ProbeOptions& options) {
    std::fprintf(stderr, "verbose: proxy=%s\n", proxy_mode(options.proxy));
    print_request_headers(options.headers);
}

void print_download_summary(const flowget::DownloadSummary& summary,
                            std::chrono::steady_clock::duration elapsed) {
    const double seconds = std::chrono::duration<double>(elapsed).count();
    std::fprintf(stderr,
                 "verbose: summary connections=%d resumed=%s resumed_from=%" PRId64
                 " fallback=%s bytes=%" PRId64 " duration=%.2fs\n",
                 summary.connections,
                 summary.resumed ? "yes" : "no",
                 summary.resumed_from_bytes,
                 summary.fallback ? "yes" : "no",
                 summary.bytes_written,
                 seconds);
    if (!summary.resume_note.empty()) {
        std::fprintf(stderr,
                     "verbose: resume_note: %s\n",
                     flowget::mask_urls_in_text(summary.resume_note).c_str());
    }
    if (!summary.fallback_reason.empty()) {
        std::fprintf(stderr,
                     "verbose: fallback_reason: %s\n",
                     flowget::mask_urls_in_text(summary.fallback_reason).c_str());
    }
}

// Runs one download with Ctrl+C wired to the engine's cancel token and reports the result. Returns
// the process exit code: 0 on success, 130 when the user interrupted (shell convention), 1 for any
// other failure.
int download_with_cancel(const flowget::DownloadOptions& options, bool verbose) {
    if (verbose) {
        print_get_options(options);
    }
    flowget::HttpClient client;
    flowget::Downloader downloader{client};

    flowget::DownloadSummary summary;
    {
        // The handler lives only for the duration of the transfer: Ctrl+C outside it keeps the
        // platform default, and a second interrupt restores it even here.
        const flowget::cli::ConsoleCancelHandler cancel_handler;
        if (!cancel_handler.installed()) {
            std::fprintf(stderr,
                         "warning: cannot install the Ctrl+C handler; an interrupt will not be "
                         "resumable\n");
        }
        const auto started = std::chrono::steady_clock::now();
        summary = downloader.download(
            options,
            [](const flowget::DownloadProgress& progress) { print_progress(progress); },
            &flowget::cli::ConsoleCancelHandler::token());
        const auto elapsed = std::chrono::steady_clock::now() - started;
        std::fprintf(stderr, "\n");
        if (verbose) {
            print_download_summary(summary, elapsed);
        }
    }

    if (!summary.ok()) {
        const flowget::ErrorCode code = flowget::classify(summary);
        print_error(flowget::describe_error(summary));
        if (code == flowget::ErrorCode::cancelled) {
            std::fprintf(stderr,
                         "note: the partial file and its resume sidecar were kept; rerun the same "
                         "command to continue\n");
        }
        return flowget::cli::exit_code_for(code);
    }

    if (summary.fallback) {
        std::fprintf(stderr,
                     "note: ranged download failed (%s); saved over a single connection\n",
                     summary.fallback_reason.c_str());
    }
    std::printf("saved %" PRId64 " bytes to %s using %d connection(s)%s\n",
                summary.bytes_written,
                options.output_path.c_str(),
                summary.connections,
                summary.checksum_verified ? " (sha256 verified)" : "");
    return 0;
}

int run_get(const std::vector<std::string>& args) {
    flowget::cli::GetParseResult parsed = flowget::cli::parse_get_args(args);
    if (parsed.help) {
        std::fputs(flowget::cli::get_help_text(kProgramName).c_str(), stdout);
        return 0;
    }
    if (!parsed.ok) {
        print_error(parsed.error);
        if (parsed.show_usage) {
            print_usage(stderr);
        }
        return 2;
    }

    flowget::DownloadOptions options = std::move(parsed.args.options);
    options.url = std::move(parsed.args.url);
    const bool verbose = parsed.args.verbose;
    // The engine reports the durable byte count once, before the first data request. A fresh
    // download reports 0 and stays silent; a resumed one tells the user what it is keeping.
    options.on_resume = [](std::int64_t bytes) {
        if (bytes <= 0) {
            return;
        }
        std::fprintf(
            stderr, "Resuming from %.1f MiB\n", static_cast<double>(bytes) / (1024.0 * 1024.0));
        std::fflush(stderr);
    };
    if (!options.expected_sha256.empty()) {
        options.on_verifying = [] {
            std::fprintf(stderr, "Verifying SHA-256...\n");
            std::fflush(stderr);
        };
    }

    return download_with_cancel(options, verbose);
}

void print_optional(std::string_view label, const std::string& value) {
    if (!value.empty()) {
        std::printf("%.*s: %s\n", static_cast<int>(label.size()), label.data(), value.c_str());
    }
}

int run_probe(const std::vector<std::string>& args) {
    flowget::cli::ProbeParseResult parsed = flowget::cli::parse_probe_args(args);
    if (parsed.help) {
        std::fputs(flowget::cli::probe_help_text(kProgramName).c_str(), stdout);
        return 0;
    }
    if (!parsed.ok) {
        print_error(parsed.error);
        if (parsed.show_usage) {
            print_usage(stderr);
        }
        return 2;
    }

    flowget::ProbeOptions options = std::move(parsed.args.options);
    options.url = std::move(parsed.args.url);
    if (parsed.args.verbose) {
        print_probe_options(options);
    }

    flowget::HttpClient client;
    const flowget::ProbeResult result = flowget::probe(client, options);

    if (!result.ok()) {
        print_error(flowget::describe_error(result));
        return flowget::cli::exit_code_for(flowget::classify(result));
    }

    // The effective URL can carry userinfo or query tokens (the request URL did); mask both like
    // every other output (S9e).
    std::printf("url: %s\n",
                flowget::mask_url_query(flowget::mask_url_userinfo(result.effective_url)).c_str());
    std::printf("status: %ld\n", result.status);
    std::printf("range_support: %s\n", flowget::range_support_name(result.range_support));
    if (result.content_length >= 0) {
        std::printf("size: %" PRId64 "\n", result.content_length);
    } else {
        std::printf("size: unknown\n");
    }
    print_optional("accept_ranges", result.accept_ranges);
    print_optional("etag", result.etag);
    print_optional("last_modified", result.last_modified);
    print_optional("content_type", result.content_type);
    print_optional("content_disposition", result.content_disposition);
    std::printf("filename: %s\n", result.suggested_filename.c_str());
    std::printf("head: %s\n", result.head_used ? "used" : "skipped");
    return 0;
}

int handle_flag(std::string_view flag) {
    if (flag == "--version" || flag == "-V") {
        std::printf("%.*s %s (C ABI v%u)\n",
                    static_cast<int>(kProgramName.size()),
                    kProgramName.data(),
                    flowget_version_string(),
                    flowget_api_version());
        std::printf("  %s\n", flowget::dependency_summary().c_str());
        return 0;
    }
    if (flag == "--help" || flag == "-h") {
        print_usage(stdout);
        return 0;
    }
    return -1;
}

int run_cli(const std::vector<std::string>& args) {
    if (args.size() < 2) {
        print_usage(stderr);
        return 2;
    }

    const std::string_view command = args[1];
    // Test-only helper (S9f1 process tests): hold the queue lock until killed. Deliberately absent
    // from the usage and help texts.
    if (command == "--test-hold-lock") {
        if (args.size() != 3) {
            print_error("--test-hold-lock requires a database path");
            return 2;
        }
        flowget::InstanceLock lock;
        const flowget::InstanceLockResult result = flowget::InstanceLock::acquire(args[2], lock);
        if (!result.locked()) {
            print_error(result.busy() ? "lock is busy" : result.error);
            return 1;
        }
        std::printf("locked\n");
        std::fflush(stdout);
        for (;;) {
            std::this_thread::sleep_for(std::chrono::hours(1));
        }
    }
    if (command == "get") {
        return run_get(args);
    }
    if (command == "probe") {
        return run_probe(args);
    }

    // Flags are mutually exclusive and terminate the process, so only argv[1] can ever be handled:
    // a loop here returns on its first iteration, which leaves its increment (and anything after
    // it) unreachable (MSVC C4702).
    const int result = handle_flag(command);
    if (result >= 0) {
        return result;
    }
    print_error("unknown argument " + std::string{command});
    print_usage(stderr);
    return 2;
}

} // namespace

#ifdef _WIN32

namespace {

// wmain receives UTF-16 from Windows; the rest of the program (and the core API) speaks UTF-8.
// Converting here keeps Turkish/CJK/emoji paths intact end to end (S3/S4 decision).
bool utf8_from_wide(std::wstring_view text, std::string& out) {
    if (text.empty()) {
        out.clear();
        return true;
    }
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    const int length = static_cast<int>(text.size());
    const int size = ::WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return false;
    }
    out.assign(static_cast<std::size_t>(size), '\0');
    return ::WideCharToMultiByte(CP_UTF8,
                                 WC_ERR_INVALID_CHARS,
                                 text.data(),
                                 length,
                                 out.data(),
                                 size,
                                 nullptr,
                                 nullptr) == size;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    // Without this, printf writes the ANSI code page and a UTF-8 path prints as mojibake.
    static_cast<void>(::SetConsoleOutputCP(CP_UTF8));

    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc > 0 ? argc : 0));
    for (int index = 0; index < argc; ++index) {
        std::string argument;
        if (!utf8_from_wide(argv[index] != nullptr ? std::wstring_view{argv[index]}
                                                   : std::wstring_view{},
                            argument)) {
            print_error("the command line is not valid UTF-16");
            return 2;
        }
        args.push_back(std::move(argument));
    }
    return run_cli(args);
}

#else

int main(int argc, char** argv) {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc > 0 ? argc : 0));
    for (int index = 0; index < argc; ++index) {
        args.emplace_back(argv[index] != nullptr ? argv[index] : "");
    }
    return run_cli(args);
}

#endif

#ifndef FLOWGET_CLI_QUEUE_ARGS_H
#define FLOWGET_CLI_QUEUE_ARGS_H

#include <flowget/download_job.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace flowget::cli {

enum class QueueCommand {
    none = 0,
    add,
    list,
    show,
    pause,
    resume,
    cancel,
    remove,
    run,
};

struct QueueArgs {
    QueueCommand command = QueueCommand::none;
    // Empty means "use default_queue_database_path()".
    std::string db_path;
    // queue add
    std::string url;
    std::string output_path;
    int priority = 0;
    std::uint64_t rate_limit_bps = 0;
    JobOptions job_options{};
    // queue list
    std::optional<flowget::DownloadState> state_filter;
    // queue show/pause/resume/cancel/remove
    std::int64_t id = 0;
    // queue cancel/remove
    bool delete_partial = false;
    bool delete_files = false;
    // queue run (S9f2). The concurrency override applies to this run only and is never persisted.
    std::optional<int> max_concurrent_override;
    bool keep_running = false;
    bool no_progress = false;
};

struct QueueParseResult {
    bool ok = false;
    bool help = false;
    bool show_usage = false;
    std::string error;
    QueueArgs args;
};

// Parses `flowget-cli queue ...` (index 0 is the program, index 1 is "queue"). `--db <path>` and
// `--help`/`-h` are accepted anywhere in the tail; each subcommand validates its own options.
// Usage errors leave ok=false and exit code 2.
QueueParseResult parse_queue_args(const std::vector<std::string>& args);

} // namespace flowget::cli

#endif /* FLOWGET_CLI_QUEUE_ARGS_H */

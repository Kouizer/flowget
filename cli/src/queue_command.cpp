#include "queue_command.h"

#include <flowget/db/database.h>
#include <flowget/db/download_repository.h>
#include <flowget/download_job.h>
#include <flowget/download_manager.h>
#include <flowget/error.h>
#include <flowget/instance_lock.h>
#include <flowget/secret_mask.h>

#include "cli_io.h"
#include "console_cancel.h"
#include "exit_code.h"
#include "help_text.h"
#include "queue_args.h"
#include "queue_progress.h"
#include "queue_run.h"

#include <atomic>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace flowget::cli {

namespace {

using flowget::db::DbError;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::DownloadRepository;
using flowget::db::JobId;

constexpr const char* kStaleRunningNote = "kilit boşta: çökme artığı olabilir, queue run kurtarır";

std::filesystem::path fs_path_from_utf8(const std::string& utf8) {
    return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
}

std::string utf8_from_fs_path(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string{text.begin(), text.end()};
}

std::string masked_error(const std::string& message) {
    return mask_sensitive_headers_in_text(mask_urls_in_text(message));
}

bool make_absolute_output(const std::string& raw, std::string& out, std::string& error) {
    const std::filesystem::path path = fs_path_from_utf8(raw);
    if (path.empty()) {
        error = "çıktı yolu boş olamaz";
        return false;
    }
    std::error_code filesystem_error;
    const std::filesystem::path absolute = std::filesystem::absolute(path, filesystem_error);
    if (filesystem_error) {
        error = "çıktı yolu mutlak yola çevrilemedi: " + filesystem_error.message();
        return false;
    }
    out = utf8_from_fs_path(absolute.lexically_normal());
    return true;
}

bool resolve_database_path(const QueueArgs& args, std::string& db_path, std::string& error) {
    if (!args.db_path.empty()) {
        db_path = args.db_path;
        return true;
    }
    db_path = flowget::db::prepare_default_queue_database_path(error);
    return !db_path.empty();
}

void print_busy_error(const flowget::InstanceLockResult& result) {
    std::string message = "kuyruk başka bir işlem tarafından kullanılıyor";
    if (result.owner_pid > 0) {
        message += " (pid " + std::to_string(result.owner_pid) + ")";
    }
    message += ". `queue run` bitince veya durdurulunca tekrar deneyin.";
    print_error(message);
}

std::string describe_operation_error(const DbError& error, JobId id, QueueCommand command) {
    switch (error.code) {
    case DbErrorCode::not_found:
        if (id > 0) {
            return "iş " + std::to_string(id) + " bulunamadı";
        }
        return "iş bulunamadı";
    case DbErrorCode::invalid_argument:
        if (command == QueueCommand::pause || command == QueueCommand::resume ||
            command == QueueCommand::cancel || command == QueueCommand::remove) {
            return "geçersiz durum geçişi (iş " + std::to_string(id) +
                   "): " + masked_error(error.message);
        }
        return "geçersiz istek: " + masked_error(error.message);
    default:
        break;
    }
    std::string message = masked_error(error.message);
    if (!message.empty()) {
        return message;
    }
    return std::string{flowget::db::db_error_code_name(error.code)};
}

int open_read_only_repository(const std::string& db_path,
                              QueueCommand command,
                              std::unique_ptr<DownloadRepository>& repository,
                              bool& db_exists) {
    std::error_code filesystem_error;
    db_exists = std::filesystem::exists(fs_path_from_utf8(db_path), filesystem_error);
    if (filesystem_error) {
        print_error(masked_error("veritabanına erişilemedi: " + filesystem_error.message()));
        return 1;
    }
    if (!db_exists) {
        return 0;
    }
    const DbResult opened = DownloadRepository::open(db_path, repository);
    if (!opened.ok()) {
        print_error(describe_operation_error(opened.error(), 0, command));
        return 1;
    }
    return 0;
}

int run_list(const QueueArgs& args, const std::string& db_path) {
    std::unique_ptr<DownloadRepository> repository;
    bool db_exists = false;
    if (const int status =
            open_read_only_repository(db_path, QueueCommand::list, repository, db_exists);
        status != 0) {
        return status;
    }
    if (!db_exists) {
        std::printf("kuyruk boş\n");
        return 0;
    }

    std::vector<flowget::DownloadJob> jobs;
    const DbResult listed =
        args.state_filter.has_value()
            ? flowget::db::list_jobs_in_state(repository->connection(), *args.state_filter, jobs)
            : flowget::db::list_jobs(repository->connection(), jobs);
    if (!listed.ok()) {
        print_error(describe_operation_error(listed.error(), 0, QueueCommand::list));
        return 1;
    }
    if (jobs.empty()) {
        std::printf("kuyruk boş\n");
        return 0;
    }
    std::printf("ID  STATE  PRIO  URL  OUTPUT  ERROR\n");
    for (const flowget::DownloadJob& job : jobs) {
        std::string state = flowget::download_state_name(job.state);
        const bool stale_running = job.state == flowget::DownloadState::running;
        if (stale_running) {
            state += "*";
        }
        const std::string url = mask_urls_in_text(job.url);
        std::printf("%" PRId64 "  %s  %d  %s  %s",
                    job.id,
                    state.c_str(),
                    job.priority,
                    url.c_str(),
                    job.output_path.c_str());
        if (!job.error_message.empty()) {
            const std::string message = masked_error(job.error_message);
            std::printf("  %s", message.c_str());
        }
        std::printf("\n");
        if (stale_running) {
            std::printf("    %s\n", kStaleRunningNote);
        }
    }
    return 0;
}

int run_show(const QueueArgs& args, const std::string& db_path) {
    std::unique_ptr<DownloadRepository> repository;
    bool db_exists = false;
    if (const int status =
            open_read_only_repository(db_path, QueueCommand::show, repository, db_exists);
        status != 0) {
        return status;
    }
    if (!db_exists) {
        print_error("iş " + std::to_string(args.id) + " bulunamadı");
        return 1;
    }

    std::optional<flowget::DownloadJob> job;
    const DbResult loaded = flowget::db::load_job(repository->connection(), args.id, job);
    if (!loaded.ok()) {
        print_error(describe_operation_error(loaded.error(), args.id, QueueCommand::show));
        return 1;
    }
    if (!job.has_value()) {
        print_error("iş " + std::to_string(args.id) + " bulunamadı");
        return 1;
    }

    flowget::JobOptions options;
    const DbResult loaded_options = repository->load_job_options(args.id, options);
    if (!loaded_options.ok()) {
        print_error(describe_operation_error(loaded_options.error(), args.id, QueueCommand::show));
        return 1;
    }
    const flowget::JobOptions masked = mask_job_options_for_display(options);

    const bool stale_running = job->state == flowget::DownloadState::running;
    std::string state = flowget::download_state_name(job->state);
    if (stale_running) {
        state += "*";
    }
    const std::string url = mask_urls_in_text(job->url);
    std::printf("id: %" PRId64 "\n", job->id);
    std::printf("state: %s\n", state.c_str());
    if (stale_running) {
        std::printf("%s\n", kStaleRunningNote);
    }
    std::printf("priority: %d\n", job->priority);
    std::printf("url: %s\n", url.c_str());
    std::printf("output: %s\n", job->output_path.c_str());
    std::printf("created_at_ms: %" PRId64 "\n", job->created_at_ms);
    std::printf("updated_at_ms: %" PRId64 "\n", job->updated_at_ms);
    std::printf("rate_limit_bps: %" PRIu64 "\n", job->rate_limit_bps);
    std::printf("error_code: %s\n", flowget::error_code_name(job->error_code));
    if (!job->error_message.empty()) {
        const std::string message = masked_error(job->error_message);
        std::printf("error: %s\n", message.c_str());
    }
    if (!masked.user_agent.empty()) {
        std::printf("user_agent: %s\n", masked.user_agent.c_str());
    }
    if (masked.proxy.has_value()) {
        std::printf("proxy: %s\n", masked.proxy->c_str());
    }
    if (masked.connections > 0) {
        std::printf("connections: %d\n", masked.connections);
    }
    if (!masked.expected_sha256.empty()) {
        std::printf("expected_sha256: %s\n", masked.expected_sha256.c_str());
    }
    for (const auto& [name, value] : masked.headers) {
        const std::string safe_value = masked_error(value);
        std::printf("header %s: %s\n", name.c_str(), safe_value.c_str());
    }
    return 0;
}

int run_mutating(const QueueArgs& args, const std::string& db_path) {
    std::string output_path = args.output_path;
    if (args.command == QueueCommand::add) {
        std::string path_error;
        if (!make_absolute_output(args.output_path, output_path, path_error)) {
            print_error(masked_error(path_error));
            return 1;
        }
    }

    flowget::ManagerOptions options;
    options.db_path = db_path;
    options.start_jobs = false;
    flowget::DownloadManager manager{std::move(options)};
    const DbResult started = manager.start();
    if (!started.ok()) {
        manager.stop();
        print_error(describe_operation_error(started.error(), 0, args.command));
        return 1;
    }

    DbResult result;
    JobId added_id = 0;
    switch (args.command) {
    case QueueCommand::add: {
        flowget::NewJob job;
        job.url = args.url;
        job.output_path = output_path;
        job.priority = args.priority;
        job.rate_limit_bps = args.rate_limit_bps;
        job.options = args.job_options;
        result = manager.enqueue(job, added_id);
        break;
    }
    case QueueCommand::pause:
        result = manager.pause(args.id);
        break;
    case QueueCommand::resume:
        result = manager.resume(args.id);
        break;
    case QueueCommand::cancel:
        result = manager.cancel(args.id, args.delete_partial);
        break;
    case QueueCommand::remove:
        result = manager.remove(args.id, args.delete_files);
        break;
    case QueueCommand::list:
    case QueueCommand::show:
    case QueueCommand::run:
    case QueueCommand::none:
        break;
    }
    manager.stop();

    if (!result.ok()) {
        print_error(describe_operation_error(result.error(), args.id, args.command));
        return 1;
    }
    switch (args.command) {
    case QueueCommand::add:
        std::printf("added job %" PRId64 "\n", added_id);
        break;
    case QueueCommand::pause:
        std::printf("job %" PRId64 " paused\n", args.id);
        break;
    case QueueCommand::resume:
        std::printf("job %" PRId64 " resumed\n", args.id);
        break;
    case QueueCommand::cancel:
        std::printf("job %" PRId64 " cancelled\n", args.id);
        break;
    case QueueCommand::remove:
        std::printf("job %" PRId64 " removed\n", args.id);
        break;
    case QueueCommand::list:
    case QueueCommand::show:
    case QueueCommand::run:
    case QueueCommand::none:
        break;
    }
    return 0;
}

std::string blocked_reason_text(flowget::BlockedReason reason) {
    switch (reason) {
    case flowget::BlockedReason::queue_paused:
        return "kuyruk duraklatılmış";
    case flowget::BlockedReason::outside_schedule:
        return "çizelge penceresi dışı";
    case flowget::BlockedReason::none:
        break;
    }
    return "bilinmeyen neden";
}

void print_run_outcome(const QueueRunOutcome& outcome) {
    if (outcome.blocked) {
        print_error("kuyruk engellendi (" + blocked_reason_text(outcome.blocked_reason) +
                    "): " + std::to_string(outcome.counts.queued) + " iş bekliyor");
    }
    const std::string summary = format_exit_summary(outcome);
    std::fwrite(summary.data(), 1, summary.size(), stderr);
    std::fflush(stderr);
}

int run_run(const QueueArgs& args, const std::string& db_path, const std::atomic<bool>& cancel) {
    std::set<JobId> pre_failed;
    {
        std::unique_ptr<DownloadRepository> repository;
        bool db_exists = false;
        if (const int status =
                open_read_only_repository(db_path, QueueCommand::run, repository, db_exists);
            status != 0) {
            return status;
        }
        if (db_exists) {
            std::vector<flowget::DownloadJob> failed;
            const DbResult listed = repository->list_by_state(DownloadState::failed, failed);
            if (!listed.ok()) {
                print_error(describe_operation_error(listed.error(), 0, QueueCommand::run));
                return 1;
            }
            for (const flowget::DownloadJob& job : failed) {
                pre_failed.insert(job.id);
            }
        }
    }

    flowget::ManagerOptions options;
    options.db_path = db_path;
    options.start_jobs = true;
    options.max_concurrent_override = args.max_concurrent_override;
    flowget::DownloadManager manager{std::move(options)};
    const DbResult started = manager.start();
    if (!started.ok()) {
        manager.stop();
        print_error(masked_error("kuyruk başlatılamadı: " +
                                 describe_operation_error(started.error(), 0, QueueCommand::run)));
        return 1;
    }

    QueueProgressReporter reporter(make_stderr_writer(), stderr_is_tty(), !args.no_progress);
    QueueRunLoopOptions loop_options;
    loop_options.keep_running = args.keep_running;
    loop_options.no_progress = args.no_progress;
    loop_options.progress = &reporter;
    const QueueRunOutcome outcome = run_queue_loop(manager, pre_failed, cancel, loop_options);
    manager.stop();
    reporter.finish();
    print_run_outcome(outcome);
    if (reporter.output_failed()) {
        print_error("ilerleme çıktısı yazılamadı");
        return outcome.exit_code == 0 ? 1 : outcome.exit_code;
    }
    return outcome.exit_code;
}

std::string queue_help_for(std::string_view program_name, QueueCommand command) {
    switch (command) {
    case QueueCommand::add:
        return queue_add_help_text(program_name);
    case QueueCommand::list:
        return queue_list_help_text(program_name);
    case QueueCommand::show:
        return queue_show_help_text(program_name);
    case QueueCommand::pause:
        return queue_id_help_text(program_name, "pause");
    case QueueCommand::resume:
        return queue_id_help_text(program_name, "resume");
    case QueueCommand::cancel:
        return queue_id_help_text(program_name, "cancel");
    case QueueCommand::remove:
        return queue_id_help_text(program_name, "remove");
    case QueueCommand::run:
        return queue_run_help_text(program_name);
    case QueueCommand::none:
        break;
    }
    return queue_help_text(program_name);
}

} // namespace

int run_queue(const std::vector<std::string>& args) {
    const QueueParseResult parsed = parse_queue_args(args);
    if (parsed.help) {
        const std::string text = queue_help_for(kProgramName, parsed.args.command);
        std::fputs(text.c_str(), stdout);
        return 0;
    }
    if (!parsed.ok) {
        print_error(parsed.error);
        if (parsed.show_usage) {
            const std::string text = queue_help_for(kProgramName, QueueCommand::none);
            std::fputs(text.c_str(), stderr);
        }
        return 2;
    }

    std::string db_path;
    std::string path_error;
    if (!resolve_database_path(parsed.args, db_path, path_error)) {
        print_error(masked_error(path_error.empty() ? "profil dizini kullanılamıyor" : path_error));
        return 1;
    }

    flowget::InstanceLock lock;
    const flowget::InstanceLockResult acquired = flowget::InstanceLock::acquire(db_path, lock);
    if (acquired.busy()) {
        print_busy_error(acquired);
        return kExitCodeQueueBusy;
    }
    if (!acquired.locked()) {
        print_error(
            masked_error(acquired.error.empty() ? "kuyruk kilidi alınamadı" : acquired.error));
        return 1;
    }

    switch (parsed.args.command) {
    case QueueCommand::list:
        return run_list(parsed.args, db_path);
    case QueueCommand::show:
        return run_show(parsed.args, db_path);
    case QueueCommand::add:
    case QueueCommand::pause:
    case QueueCommand::resume:
    case QueueCommand::cancel:
    case QueueCommand::remove:
        return run_mutating(parsed.args, db_path);
    case QueueCommand::run: {
        const ConsoleCancelHandler cancel_handler;
        return run_run(parsed.args, db_path, ConsoleCancelHandler::token());
    }
    case QueueCommand::none:
        break;
    }
    return 2;
}

} // namespace flowget::cli

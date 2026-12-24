// S9f1 real-process tests for the offline `queue` CLI: usage errors, secret masking, state
// transitions, the advisory lock, relative path storage, file deletion, read-only list/show and
// the default profile path.

#include <flowget/db/download_repository.h>
#include <flowget/download_job.h>

#include "support/child_process.h"
#include "support/temp_dir.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#ifdef _WIN32

#include <process.h>

#else

#include <cerrno>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

#endif

namespace {

using flowget::DownloadJob;
using flowget::DownloadState;
using flowget::JobOptions;
using flowget::JobUpdate;
using flowget::NewJob;
using flowget::db::DbResult;
using flowget::db::DownloadRepository;
using flowget::db::JobId;
using flowget::test::ChildProcess;
using flowget::test::CompletedRun;
using flowget::test::from_utf8;
using flowget::test::run_to_completion;
using flowget::test::TempDir;
using flowget::test::to_utf8;

#ifndef _WIN32

struct ClosedPipeRun {
    bool exited = false;
    int exit_code = -1;
    std::string out;
};

// POSIX-only: stdout goes to a file, stderr goes to the write end of a pipe whose read end is
// closed before the child is spawned. The child's first progress write therefore gets EPIPE (or
// SIGPIPE if the CLI has not ignored it).
ClosedPipeRun run_with_closed_stderr_pipe(const std::vector<std::string>& arguments,
                                          const std::filesystem::path& directory,
                                          const std::string& name,
                                          std::chrono::milliseconds timeout) {
    ClosedPipeRun result;
    const std::filesystem::path out_path = directory / (name + ".out");
    std::vector<std::string> storage;
    storage.push_back(flowget::test::cli_path().string());
    storage.insert(storage.end(), arguments.begin(), arguments.end());
    std::vector<char*> argv;
    argv.reserve(storage.size() + 1);
    for (std::string& argument : storage) {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);

    int pipe_fds[2] = {-1, -1};
    if (::pipe(pipe_fds) != 0) {
        return result;
    }
    // Close the reader before spawning: the pipe has no reader, so writing to stderr fails at once.
    ::close(pipe_fds[0]);
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        ::close(pipe_fds[1]);
        return result;
    }
    const int open_result = posix_spawn_file_actions_addopen(
        &actions, STDOUT_FILENO, out_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    const int dup_result = posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDERR_FILENO);
    const int close_result = posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);
    posix_spawnattr_t attributes;
    int attribute_result = posix_spawnattr_init(&attributes);
    if (attribute_result == 0) {
        attribute_result = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    }
    if (attribute_result == 0) {
        attribute_result = posix_spawnattr_setpgroup(&attributes, 0);
    }

    pid_t pid = -1;
    int spawn_error = EINVAL;
    if (open_result == 0 && dup_result == 0 && close_result == 0 && attribute_result == 0) {
        spawn_error = posix_spawn(
            &pid, flowget::test::cli_path().c_str(), &actions, &attributes, argv.data(), environ);
    }
    if (attribute_result == 0) {
        static_cast<void>(posix_spawnattr_destroy(&attributes));
    }
    static_cast<void>(posix_spawn_file_actions_destroy(&actions));
    ::close(pipe_fds[1]);
    if (spawn_error != 0) {
        return result;
    }

    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    bool done = false;
    while (true) {
        const pid_t waited = ::waitpid(pid, &status, WNOHANG);
        if (waited == pid) {
            done = true;
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            static_cast<void>(::kill(pid, SIGKILL));
            static_cast<void>(::waitpid(pid, &status, 0));
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    result.exited = done;
    if (done) {
        if (WIFEXITED(status) != 0) {
            result.exit_code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status) != 0) {
            result.exit_code = 128 + WTERMSIG(status);
        }
    }
    result.out = flowget::test::read_text_file(out_path);
    return result;
}

#endif

constexpr const char* kSecret = "S3CR3T-xyz";

CompletedRun run_queue(const std::vector<std::string>& args,
                       const std::filesystem::path& directory,
                       const std::string& name) {
    return run_to_completion(args, directory, name);
}

void write_file(const std::filesystem::path& path, const std::string& content) {
    std::ofstream stream{path, std::ios::binary | std::ios::trunc};
    ASSERT_TRUE(stream.is_open()) << path.string();
    stream << content;
}

std::unique_ptr<DownloadRepository> open_repo(const std::string& db_path) {
    std::unique_ptr<DownloadRepository> repository;
    const DbResult opened = DownloadRepository::open(db_path, repository);
    EXPECT_TRUE(opened.ok()) << opened.error().message;
    return repository;
}

std::optional<DownloadJob> load_job(DownloadRepository& repository, JobId id) {
    std::optional<DownloadJob> job;
    const DbResult loaded = repository.load(id, job);
    EXPECT_TRUE(loaded.ok()) << loaded.error().message;
    return job;
}

class EnvironmentGuard {
public:
    explicit EnvironmentGuard(const char* name) : name_(name) {
#ifdef _WIN32
        char* current = nullptr;
        std::size_t size = 0;
        if (::_dupenv_s(&current, &size, name_.c_str()) == 0 && current != nullptr) {
            had_value_ = true;
            value_ = current;
            std::free(current);
        }
#else
        const char* current = std::getenv(name_.c_str());
        if (current != nullptr) {
            had_value_ = true;
            value_ = current;
        }
#endif
    }

    ~EnvironmentGuard() {
        if (had_value_) {
            set(value_);
        } else {
            clear();
        }
    }

    EnvironmentGuard(const EnvironmentGuard&) = delete;
    EnvironmentGuard& operator=(const EnvironmentGuard&) = delete;

    void set(const std::string& value) const {
#ifdef _WIN32
        static_cast<void>(_putenv_s(name_.c_str(), value.c_str()));
#else
        static_cast<void>(::setenv(name_.c_str(), value.c_str(), 1));
#endif
    }

    void clear() const {
#ifdef _WIN32
        static_cast<void>(_putenv_s(name_.c_str(), ""));
#else
        static_cast<void>(::unsetenv(name_.c_str()));
#endif
    }

private:
    std::string name_;
    std::string value_;
    bool had_value_ = false;
};

TEST(QueueCli, RunHelpIsAvailableAndListedInTopLevelHelp) {
    const TempDir directory;
    const CompletedRun run_help =
        run_to_completion({"queue", "run", "--help"}, directory.path(), "run_help");
    ASSERT_TRUE(run_help.exited);
    EXPECT_EQ(run_help.exit_code, 0) << run_help.err;
    EXPECT_NE(run_help.out.find("queue run [--db <path>] [--max-concurrent N] "
                                "[--keep-running] [--no-progress]"),
              std::string::npos)
        << run_help.out;
    EXPECT_NE(run_help.out.find("--max-concurrent"), std::string::npos) << run_help.out;

    const CompletedRun queue_help =
        run_to_completion({"queue", "--help"}, directory.path(), "queue_help");
    ASSERT_TRUE(queue_help.exited);
    EXPECT_EQ(queue_help.exit_code, 0) << queue_help.err;
    EXPECT_NE(queue_help.out.find("  run "), std::string::npos) << queue_help.out;

    const CompletedRun top_help = run_to_completion({"--help"}, directory.path(), "top_help");
    ASSERT_TRUE(top_help.exited);
    EXPECT_EQ(top_help.exit_code, 0) << top_help.err;
    EXPECT_NE(top_help.out.find("run queued jobs"), std::string::npos) << top_help.out;
}

TEST(QueueCli, UsageErrorsExitWithTwo) {
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "queue.db");
    const std::vector<std::vector<std::string>> invocations = {
        {"queue", "add", "https://example.test/a"},
        {"queue", "bogus"},
        {"queue", "show", "1", "2", "--db", db_path},
        {"queue", "show", "abc", "--db", db_path},
        {"queue",
         "add",
         "https://example.test/a",
         "-o",
         "x",
         "--connections",
         "0",
         "--db",
         db_path},
        {"queue"},
        {"queue", "list", "--state", "bogus", "--db", db_path},
    };
    for (const std::vector<std::string>& args : invocations) {
        const CompletedRun run = run_to_completion(args, directory.path(), "usage");
        ASSERT_TRUE(run.exited) << args[1];
        EXPECT_EQ(run.exit_code, 2) << args[1] << " out=" << run.out << " err=" << run.err;
        EXPECT_FALSE(run.err.empty()) << args[1];
    }
    EXPECT_FALSE(std::filesystem::exists(directory.path() / "queue.db"));
}

TEST(QueueCli, AddListShowTransitionsAndSecretMasking) {
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "queue.db");
    const std::string output = to_utf8(directory.path() / "file.bin");
    const std::string url = std::string{"https://example.test/file.bin?token="} + kSecret;

    const CompletedRun added =
        run_to_completion({"queue",
                           "add",
                           url,
                           "-o",
                           output,
                           "--header",
                           std::string{"Authorization: Bearer "} + kSecret,
                           "--cookie",
                           std::string{"sid="} + kSecret,
                           "--proxy",
                           std::string{"http://u:"} + kSecret + "@127.0.0.1:1",
                           "--db",
                           db_path},
                          directory.path(),
                          "add");
    ASSERT_TRUE(added.exited);
    ASSERT_EQ(added.exit_code, 0) << added.err;
    EXPECT_NE(added.out.find("added job 1"), std::string::npos) << added.out;
    EXPECT_EQ(added.err.find(kSecret), std::string::npos) << added.err;

    const auto check_masked = [&](const std::vector<std::string>& args,
                                  const std::string& name) -> CompletedRun {
        const CompletedRun run = run_queue(args, directory.path(), name);
        EXPECT_TRUE(run.exited) << name;
        EXPECT_EQ(run.exit_code, 0) << name << " err=" << run.err;
        EXPECT_EQ(run.out.find(kSecret), std::string::npos) << name << " out=" << run.out;
        EXPECT_EQ(run.err.find(kSecret), std::string::npos) << name << " err=" << run.err;
        return run;
    };

    const CompletedRun list = check_masked({"queue", "list", "--db", db_path}, "list1");
    EXPECT_NE(list.out.find("queued"), std::string::npos) << list.out;
    EXPECT_NE(list.out.find("token=***"), std::string::npos) << list.out;
    EXPECT_NE(list.out.find(output), std::string::npos) << list.out;

    const CompletedRun show = check_masked({"queue", "show", "1", "--db", db_path}, "show");
    EXPECT_NE(show.out.find("authorization: ***"), std::string::npos) << show.out;
    EXPECT_NE(show.out.find("cookie: ***"), std::string::npos) << show.out;
    EXPECT_NE(show.out.find("http://***@127.0.0.1:1"), std::string::npos) << show.out;
    EXPECT_NE(show.out.find("token=***"), std::string::npos) << show.out;

    struct Step {
        std::vector<std::string> command;
        std::string name;
        std::string expected_state;
    };

    const std::vector<Step> steps = {
        {{"queue", "pause", "1", "--db", db_path}, "pause", "paused"},
        {{"queue", "resume", "1", "--db", db_path}, "resume", "queued"},
        {{"queue", "cancel", "1", "--db", db_path}, "cancel", "cancelled"},
    };
    for (const Step& step : steps) {
        const CompletedRun run = check_masked(step.command, step.name);
        EXPECT_NE(run.out.find("job 1"), std::string::npos) << run.out;
        const CompletedRun after =
            check_masked({"queue", "list", "--db", db_path}, step.name + "_list");
        EXPECT_NE(after.out.find(step.expected_state), std::string::npos) << after.out;
    }

    const CompletedRun removed = check_masked({"queue", "remove", "1", "--db", db_path}, "remove");
    EXPECT_NE(removed.out.find("job 1"), std::string::npos) << removed.out;
    const CompletedRun empty = check_masked({"queue", "list", "--db", db_path}, "list_empty");
    EXPECT_NE(empty.out.find("kuyruk boş"), std::string::npos) << empty.out;
}

TEST(QueueCli, BusyLockExitsWithFourAndNamesTheOwnerPid) {
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "queue.db");

    ChildProcess child;
    std::string error;
    ASSERT_TRUE(child.start({"--test-hold-lock", db_path},
                            directory.path() / "holder.out",
                            directory.path() / "holder.err",
                            true,
                            error))
        << error;
    // Wait for the child's own marker: polling by acquiring the lock from the parent can win the
    // race against the one-shot holder and make it exit as busy.
    ASSERT_TRUE(flowget::test::wait_for_output(
        directory.path() / "holder.out", "locked", child, std::chrono::seconds{10}, error))
        << error << ": " << flowget::test::read_text_file(directory.path() / "holder.err");

    const CompletedRun list =
        run_to_completion({"queue", "list", "--db", db_path}, directory.path(), "busy_list");
    ASSERT_TRUE(list.exited);
    EXPECT_EQ(list.exit_code, 4) << list.err;
    EXPECT_NE(list.err.find("kuyruk başka bir işlem tarafından kullanılıyor"), std::string::npos)
        << list.err;
    EXPECT_NE(list.err.find("pid " + std::to_string(child.pid())), std::string::npos) << list.err;

    ASSERT_TRUE(child.kill(error)) << error;
}

TEST(QueueCli, RelativeOutputIsStoredAbsoluteWithUtf8Preserved) {
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "queue.db");
    const std::string relative = "rel_\xC3\xA7\xC4\xB1kt\xC4\xB1/out.bin";
    const CompletedRun added = run_to_completion(
        {"queue", "add", "https://example.test/f.bin", "-o", relative, "--db", db_path},
        directory.path(),
        "add_relative");
    ASSERT_TRUE(added.exited);
    ASSERT_EQ(added.exit_code, 0) << added.err;

    const std::filesystem::path expected =
        (std::filesystem::current_path() / from_utf8(relative)).lexically_normal();
    auto repository = open_repo(db_path);
    ASSERT_NE(repository, nullptr);
    const std::optional<DownloadJob> job = load_job(*repository, 1);
    ASSERT_TRUE(job.has_value());
    EXPECT_EQ(job->output_path, to_utf8(expected));
    EXPECT_TRUE(std::filesystem::path{from_utf8(job->output_path)}.is_absolute());

    // The user did not pass any shared option, so every job option stays at its unset default.
    JobOptions options;
    const DbResult loaded = repository->load_job_options(1, options);
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_TRUE(options.user_agent.empty());
    EXPECT_FALSE(options.proxy.has_value());
    EXPECT_EQ(options.connections, 0);
    EXPECT_TRUE(options.expected_sha256.empty());
    EXPECT_TRUE(options.headers.empty());
    EXPECT_EQ(job->rate_limit_bps, 0U);
    EXPECT_EQ(job->priority, 0);

    const CompletedRun with_options =
        run_to_completion({"queue",
                           "add",
                           "https://example.test/g.bin",
                           "-o",
                           to_utf8(directory.path() / "g.bin"),
                           "--priority",
                           "3",
                           "--connections",
                           "5",
                           "--rate-limit",
                           "2M",
                           "--user-agent",
                           "FlowGet-test/1",
                           "--header",
                           "Authorization: Bearer x",
                           "--sha256",
                           "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD",
                           "--db",
                           db_path},
                          directory.path(),
                          "add_options");
    ASSERT_TRUE(with_options.exited);
    ASSERT_EQ(with_options.exit_code, 0) << with_options.err;
    const std::optional<DownloadJob> second = load_job(*repository, 2);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->priority, 3);
    EXPECT_EQ(second->rate_limit_bps, 2U * 1024U * 1024U);
    JobOptions second_options;
    ASSERT_TRUE(repository->load_job_options(2, second_options).ok());
    EXPECT_EQ(second_options.user_agent, "FlowGet-test/1");
    EXPECT_EQ(second_options.connections, 5);
    EXPECT_EQ(second_options.expected_sha256,
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    ASSERT_EQ(second_options.headers.size(), 1U);
    EXPECT_EQ(second_options.headers.front().first, "authorization");
    EXPECT_EQ(second_options.headers.front().second, "Bearer x");
}

TEST(QueueCli, DeleteFlagsRemoveOutputAndSidecar) {
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "queue.db");
    const std::filesystem::path partial = directory.path() / "partial.bin";
    const std::filesystem::path files = directory.path() / "files.bin";

    const CompletedRun add_partial = run_to_completion(
        {"queue", "add", "https://example.test/a", "-o", to_utf8(partial), "--db", db_path},
        directory.path(),
        "add_partial");
    ASSERT_TRUE(add_partial.exited);
    ASSERT_EQ(add_partial.exit_code, 0) << add_partial.err;
    const CompletedRun add_files = run_to_completion(
        {"queue", "add", "https://example.test/b", "-o", to_utf8(files), "--db", db_path},
        directory.path(),
        "add_files");
    ASSERT_TRUE(add_files.exited);
    ASSERT_EQ(add_files.exit_code, 0) << add_files.err;

    write_file(partial, "partial");
    write_file(std::filesystem::path{to_utf8(partial) + ".flowget"}, "sidecar");
    write_file(files, "files");
    write_file(std::filesystem::path{to_utf8(files) + ".flowget"}, "sidecar");

    const CompletedRun cancelled =
        run_to_completion({"queue", "cancel", "1", "--delete-partial", "--db", db_path},
                          directory.path(),
                          "cancel_delete");
    ASSERT_TRUE(cancelled.exited);
    ASSERT_EQ(cancelled.exit_code, 0) << cancelled.err;
    EXPECT_FALSE(std::filesystem::exists(partial));
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path{to_utf8(partial) + ".flowget"}));
    EXPECT_TRUE(std::filesystem::exists(files));

    const CompletedRun removed =
        run_to_completion({"queue", "remove", "2", "--delete-files", "--db", db_path},
                          directory.path(),
                          "remove_files");
    ASSERT_TRUE(removed.exited);
    ASSERT_EQ(removed.exit_code, 0) << removed.err;
    EXPECT_FALSE(std::filesystem::exists(files));
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path{to_utf8(files) + ".flowget"}));

    const CompletedRun list =
        run_to_completion({"queue", "list", "--db", db_path}, directory.path(), "list_after");
    ASSERT_TRUE(list.exited);
    ASSERT_EQ(list.exit_code, 0) << list.err;
    EXPECT_NE(list.out.find("cancelled"), std::string::npos) << list.out;
    EXPECT_EQ(list.out.find("files.bin"), std::string::npos) << list.out;
}

TEST(QueueCli, ListAndShowAreReadOnlyAndShowRunningCrashHint) {
    const TempDir directory;
    const std::filesystem::path db_file = directory.path() / "queue.db";
    const std::string db_path = to_utf8(db_file);
    const std::string output = to_utf8(directory.path() / "crashed.bin");

    JobId id = 0;
    {
        auto repository = open_repo(db_path);
        ASSERT_NE(repository, nullptr);
        NewJob job;
        job.url = "https://example.test/crashed.bin";
        job.output_path = output;
        const DbResult added = repository->enqueue(100, job, id);
        ASSERT_TRUE(added.ok()) << added.error().message;
        JobUpdate running;
        running.id = id;
        running.state = DownloadState::running;
        running.updated_at_ms = 222;
        const DbResult updated = repository->update(running);
        ASSERT_TRUE(updated.ok()) << updated.error().message;
        const DbResult logged = repository->connection().execute(
            "INSERT INTO log_events (ts, level, download_id, message) "
            "VALUES (150, 2, NULL, 'sentinel')");
        ASSERT_TRUE(logged.ok()) << logged.error().message;
    }

    const CompletedRun list =
        run_to_completion({"queue", "list", "--db", db_path}, directory.path(), "list_running");
    ASSERT_TRUE(list.exited);
    ASSERT_EQ(list.exit_code, 0) << list.err;
    EXPECT_NE(list.out.find("running*"), std::string::npos) << list.out;
    EXPECT_NE(list.out.find("kilit boşta: çökme artığı olabilir, queue run kurtarır"),
              std::string::npos)
        << list.out;

    const CompletedRun show = run_to_completion(
        {"queue", "show", "1", "--db", db_path}, directory.path(), "show_running");
    ASSERT_TRUE(show.exited);
    ASSERT_EQ(show.exit_code, 0) << show.err;
    EXPECT_NE(show.out.find("running*"), std::string::npos) << show.out;

    auto repository = open_repo(db_path);
    ASSERT_NE(repository, nullptr);
    const std::optional<DownloadJob> job = load_job(*repository, id);
    ASSERT_TRUE(job.has_value());
    EXPECT_EQ(job->state, DownloadState::running);
    EXPECT_EQ(job->updated_at_ms, 222);
    EXPECT_EQ(job->error_code, flowget::ErrorCode::ok);

    // S9f1 (c): list/show must not write an event or run recovery; the sentinel row is still the
    // only log event and the manual running row was left untouched.
    flowget::db::Statement count;
    ASSERT_TRUE(repository->connection().prepare("SELECT COUNT(*) FROM log_events", count).ok());
    ASSERT_EQ(count.step(), flowget::db::StepOutcome::row);
    EXPECT_EQ(count.column_int64(0), 1);
}

TEST(QueueCli, InvalidTransitionsAndMissingIdsExitWithOneAndTurkishError) {
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "queue.db");
    const std::string output = to_utf8(directory.path() / "job.bin");
    const CompletedRun added = run_to_completion(
        {"queue", "add", "https://example.test/job.bin", "-o", output, "--db", db_path},
        directory.path(),
        "add_transition");
    ASSERT_TRUE(added.exited);
    ASSERT_EQ(added.exit_code, 0) << added.err;

    const CompletedRun pause =
        run_to_completion({"queue", "pause", "1", "--db", db_path}, directory.path(), "pause");
    ASSERT_TRUE(pause.exited);
    ASSERT_EQ(pause.exit_code, 0) << pause.err;

    const CompletedRun pause_again = run_to_completion(
        {"queue", "pause", "1", "--db", db_path}, directory.path(), "pause_again");
    ASSERT_TRUE(pause_again.exited);
    EXPECT_EQ(pause_again.exit_code, 1) << pause_again.err;
    EXPECT_NE(pause_again.err.find("geçersiz"), std::string::npos) << pause_again.err;

    const CompletedRun resume =
        run_to_completion({"queue", "resume", "1", "--db", db_path}, directory.path(), "resume");
    ASSERT_TRUE(resume.exited);
    ASSERT_EQ(resume.exit_code, 0) << resume.err;

    const CompletedRun resume_again = run_to_completion(
        {"queue", "resume", "1", "--db", db_path}, directory.path(), "resume_again");
    ASSERT_TRUE(resume_again.exited);
    EXPECT_EQ(resume_again.exit_code, 1) << resume_again.err;

    for (const char* command : {"show", "pause", "resume", "cancel", "remove"}) {
        const CompletedRun missing = run_to_completion(
            {"queue", command, "999", "--db", db_path}, directory.path(), "missing");
        ASSERT_TRUE(missing.exited) << command;
        EXPECT_EQ(missing.exit_code, 1) << command << " err=" << missing.err;
        EXPECT_NE(missing.err.find("bulunamadı"), std::string::npos)
            << command << " err=" << missing.err;
    }
}

TEST(QueueCli, HelpListsEverySubcommandAndNeverMentionsQueueRun) {
    const TempDir directory;

    struct HelpCase {
        std::vector<std::string> args;
        std::string must_contain;
    };

    const std::vector<HelpCase> cases = {
        {{"queue", "--help"}, "cancel"},
        {{"queue", "add", "--help"}, "--priority"},
        {{"queue", "list", "--help"}, "--state"},
        {{"queue", "show", "--help"}, "queue show"},
        {{"queue", "pause", "--help"}, "queue pause"},
        {{"queue", "resume", "--help"}, "queue resume"},
        {{"queue", "cancel", "--help"}, "--delete-partial"},
        {{"queue", "remove", "--help"}, "--delete-files"},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const HelpCase& help_case = cases[index];
        const CompletedRun run =
            run_to_completion(help_case.args, directory.path(), "help_" + std::to_string(index));
        ASSERT_TRUE(run.exited) << help_case.args[1];
        EXPECT_EQ(run.exit_code, 0) << help_case.args[1] << " err=" << run.err;
        EXPECT_NE(run.out.find("Usage:"), std::string::npos) << run.out;
        EXPECT_NE(run.out.find(help_case.must_contain), std::string::npos)
            << help_case.args[1] << " out=" << run.out;
        EXPECT_EQ(run.out.find("queue run"), std::string::npos)
            << help_case.args[1] << " out=" << run.out;
    }
    const CompletedRun queue_help =
        run_to_completion({"queue", "--help"}, directory.path(), "qhelp");
    ASSERT_TRUE(queue_help.exited);
    ASSERT_EQ(queue_help.exit_code, 0);
    EXPECT_EQ(queue_help.out.find("queue run"), std::string::npos) << queue_help.out;
    EXPECT_NE(queue_help.out.find("  4    "), std::string::npos) << queue_help.out;
}

TEST(QueueCli, DefaultDatabasePathIsCreatedOnFirstUse) {
    const TempDir directory;
#ifdef _WIN32
    const EnvironmentGuard env{"LOCALAPPDATA"};
    env.set(to_utf8(directory.path()));
    const std::filesystem::path expected_db = directory.path() / "FlowGet" / "flowget.db";
#else
    const EnvironmentGuard env{"XDG_DATA_HOME"};
    env.set(to_utf8(directory.path()));
    const std::filesystem::path expected_db = directory.path() / "flowget" / "flowget.db";
#endif

    const CompletedRun added = run_to_completion({"queue",
                                                  "add",
                                                  "https://example.test/profile.bin",
                                                  "-o",
                                                  to_utf8(directory.path() / "profile.bin")},
                                                 directory.path(),
                                                 "add_default");
    ASSERT_TRUE(added.exited);
    ASSERT_EQ(added.exit_code, 0) << added.err;
    EXPECT_TRUE(std::filesystem::exists(expected_db));
#ifndef _WIN32
    struct stat info{};
    ASSERT_EQ(::stat(expected_db.parent_path().c_str(), &info), 0);
    EXPECT_EQ(static_cast<unsigned>(info.st_mode) & 0777U, 0700U);
#endif

    const CompletedRun list =
        run_to_completion({"queue", "list"}, directory.path(), "list_default");
    ASSERT_TRUE(list.exited);
    ASSERT_EQ(list.exit_code, 0) << list.err;
    EXPECT_NE(list.out.find("https://example.test/profile.bin"), std::string::npos) << list.out;

    auto repository = open_repo(to_utf8(expected_db));
    ASSERT_NE(repository, nullptr);
    const std::optional<DownloadJob> job = load_job(*repository, 1);
    ASSERT_TRUE(job.has_value());
    EXPECT_EQ(job->state, DownloadState::queued);
}

TEST(QueueCli, ClosedStderrPipeDoesNotKillRunAndLockIsReleased) {
#ifdef _WIN32
    GTEST_SKIP() << "closed stderr pipe (EPIPE/SIGPIPE) behavior is POSIX-only";
#else
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "closed_pipe.db");
    const ClosedPipeRun run = run_with_closed_stderr_pipe({"queue", "run", "--db", db_path},
                                                          directory.path(),
                                                          "closed_pipe_run",
                                                          std::chrono::milliseconds{10'000});
    ASSERT_TRUE(run.exited) << "queue run did not exit after its stderr pipe was closed";
    // 128 + SIGPIPE (141) means the process was killed without cleanup.
    EXPECT_EQ(run.exit_code, 0) << "stderr closed must not kill the process (SIGPIPE)";

    // Normal cleanup: the queue lock was released by the normal return path.
    const CompletedRun list =
        run_to_completion({"queue", "list", "--db", db_path}, directory.path(), "closed_pipe_list");
    ASSERT_TRUE(list.exited);
    EXPECT_EQ(list.exit_code, 0) << list.err;
#endif
}

} // namespace

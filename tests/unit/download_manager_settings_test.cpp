#include <flowget/db/database.h>
#include <flowget/db/settings_repository.h>
#include <flowget/download_manager.h>

#include "download_manager_support.h"
#include "support/temp_dir.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using flowget::DownloadManager;
using flowget::DownloadOptions;
using flowget::DownloadState;
using flowget::DownloadSummary;
using flowget::ManagerOptions;
using flowget::NewJob;
using flowget::RetrySettings;
using flowget::db::Database;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::JobId;
using flowget::db::LogSettings;
using flowget::db::NetworkSettings;
using flowget::db::settings_keys::kLogLevel;
using flowget::db::settings_keys::kLogMaxEvents;
using flowget::test::make_new_job;
using flowget::test::require_enqueue;
using flowget::test::require_ok;
using flowget::test::TempDir;
using flowget::test::utf8_path;
using flowget::test::wait_state;

struct CapturedCalls {
    mutable std::mutex mutex;
    std::vector<DownloadOptions> calls;

    void push(const DownloadOptions& options) {
        const std::lock_guard lock(mutex);
        calls.push_back(options);
    }

    [[nodiscard]] std::vector<DownloadOptions> snapshot() const {
        const std::lock_guard lock(mutex);
        return calls;
    }
};

ManagerOptions base_options(const std::filesystem::path& db_path) {
    ManagerOptions options;
    options.db_path = utf8_path(db_path);
    return options;
}

DownloadSummary quick_success() {
    DownloadSummary summary;
    summary.bytes_written = 1;
    summary.http.response.content_length = 1;
    return summary;
}

std::shared_ptr<CapturedCalls> attach_capture(ManagerOptions& options) {
    auto captured = std::make_shared<CapturedCalls>();
    options.runner = [captured](const DownloadOptions& call,
                                const flowget::ProgressCallback&,
                                const std::atomic<bool>*) {
        captured->push(call);
        return quick_success();
    };
    return captured;
}

DownloadOptions run_plain_job(DownloadManager& manager,
                              const std::shared_ptr<CapturedCalls>& captured,
                              const std::filesystem::path& directory,
                              const std::string& name) {
    const std::size_t expected = captured->snapshot().size() + 1;
    const JobId id =
        require_enqueue(manager, make_new_job(name, utf8_path(directory / (name + ".bin"))));
    EXPECT_TRUE(wait_state(manager, id, DownloadState::completed));
    const std::vector<DownloadOptions> calls = captured->snapshot();
    EXPECT_EQ(calls.size(), expected);
    return calls.empty() ? DownloadOptions{} : calls.back();
}

NetworkSettings valid_settings() {
    NetworkSettings settings;
    settings.user_agent = "FlowGet-Global/2.0";
    settings.proxy = "http://global-proxy.test:8080";
    settings.connections = 12;
    settings.max_no_progress_attempts = 9;
    settings.base_backoff_ms = 700;
    settings.backoff_cap_ms = 5000;
    settings.stall_timeout_ms = 4321;
    return settings;
}

void expect_retry(const RetrySettings& retry, const RetrySettings& expected) {
    EXPECT_EQ(retry.progress_reset_bytes, expected.progress_reset_bytes);
    EXPECT_EQ(retry.max_consecutive_no_progress_attempts,
              expected.max_consecutive_no_progress_attempts);
    EXPECT_EQ(retry.max_retry_wait_without_progress, expected.max_retry_wait_without_progress);
    EXPECT_EQ(retry.max_no_progress_wall, expected.max_no_progress_wall);
    EXPECT_EQ(retry.base_backoff, expected.base_backoff);
    EXPECT_EQ(retry.backoff_cap, expected.backoff_cap);
    EXPECT_EQ(retry.retry_after_cap, expected.retry_after_cap);
    EXPECT_EQ(retry.retry_after_floor, expected.retry_after_floor);
    EXPECT_EQ(retry.stall_timeout, expected.stall_timeout);
}

TEST(DownloadManagerSettings, DefaultProviderAppliesJobOverGlobalOverBuiltinPrecedence) {
    TempDir directory;
    ManagerOptions options = base_options(directory.path() / "settings.db");
    options.default_connections = 7;
    auto captured = attach_capture(options);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    // Built-in layer: no global or per-job settings yet.
    const NetworkSettings initial = manager.network_settings();
    EXPECT_FALSE(initial.user_agent.has_value());
    EXPECT_FALSE(initial.proxy.has_value());
    EXPECT_FALSE(initial.connections.has_value());
    EXPECT_FALSE(initial.max_no_progress_attempts.has_value());
    EXPECT_FALSE(initial.base_backoff_ms.has_value());
    EXPECT_FALSE(initial.backoff_cap_ms.has_value());
    EXPECT_FALSE(initial.stall_timeout_ms.has_value());

    const DownloadOptions builtin = run_plain_job(manager, captured, directory.path(), "builtin");
    EXPECT_EQ(builtin.url, "https://example.test/builtin");
    EXPECT_EQ(builtin.user_agent, "FlowGet/0.1.0");
    EXPECT_EQ(builtin.connections, 7);
    EXPECT_FALSE(builtin.proxy.has_value());
    EXPECT_TRUE(builtin.headers.empty());
    EXPECT_TRUE(builtin.expected_sha256.empty());
    EXPECT_NE(builtin.rate_limiter, nullptr);
    expect_retry(builtin.retry, RetrySettings{});

    // Global layer: applies to jobs without per-job options.
    const NetworkSettings globals = valid_settings();
    require_ok(manager.set_network_settings(globals));
    const NetworkSettings stored = manager.network_settings();
    EXPECT_EQ(stored.user_agent, globals.user_agent);
    EXPECT_EQ(stored.proxy, globals.proxy);
    EXPECT_EQ(stored.connections, globals.connections);
    EXPECT_EQ(stored.max_no_progress_attempts, globals.max_no_progress_attempts);
    EXPECT_EQ(stored.base_backoff_ms, globals.base_backoff_ms);
    EXPECT_EQ(stored.backoff_cap_ms, globals.backoff_cap_ms);
    EXPECT_EQ(stored.stall_timeout_ms, globals.stall_timeout_ms);

    const DownloadOptions global_only =
        run_plain_job(manager, captured, directory.path(), "global");
    EXPECT_EQ(global_only.user_agent, "FlowGet-Global/2.0");
    EXPECT_EQ(global_only.connections, 12);
    ASSERT_TRUE(global_only.proxy.has_value());
    EXPECT_EQ(*global_only.proxy, "http://global-proxy.test:8080");
    EXPECT_TRUE(global_only.headers.empty());
    RetrySettings expected_retry;
    expected_retry.max_consecutive_no_progress_attempts = 9;
    expected_retry.base_backoff = 700ms;
    expected_retry.backoff_cap = 5000ms;
    expected_retry.stall_timeout = 4321ms;
    expect_retry(global_only.retry, expected_retry);

    // Per-job layer wins over the global layer for every per-job field; retry stays global.
    NewJob job = make_new_job("job", utf8_path(directory.path() / "job.bin"));
    job.options.user_agent = "FlowGet-Job/3.0";
    job.options.proxy = "http://job-proxy.test:3128";
    job.options.connections = 4;
    job.options.expected_sha256 = std::string(64, 'c');
    job.options.headers = {{"Authorization", "Bearer S3CR3T-xyz"},
                           {"X-Custom", "visible"},
                           {"X-One", "first"},
                           {"x-one", "second"}};
    const JobId job_id = require_enqueue(manager, job);
    ASSERT_TRUE(wait_state(manager, job_id, DownloadState::completed));
    const std::vector<DownloadOptions> calls = captured->snapshot();
    ASSERT_FALSE(calls.empty());
    const DownloadOptions& job_call = calls.back();
    EXPECT_EQ(job_call.user_agent, "FlowGet-Job/3.0");
    EXPECT_EQ(job_call.connections, 4);
    ASSERT_TRUE(job_call.proxy.has_value());
    EXPECT_EQ(*job_call.proxy, "http://job-proxy.test:3128");
    EXPECT_EQ(job_call.expected_sha256, std::string(64, 'c'));
    const std::map<std::string, std::string> expected_headers = {
        {"authorization", "Bearer S3CR3T-xyz"},
        {"x-custom", "visible"},
        {"x-one", "second"},
    };
    EXPECT_EQ(job_call.headers, expected_headers);
    expect_retry(job_call.retry, expected_retry);
    EXPECT_NE(job_call.rate_limiter, nullptr);

    // Blank per-job fields fall back to the global layer.
    NewJob blank = make_new_job("blank", utf8_path(directory.path() / "blank.bin"));
    blank.options.user_agent = "";
    blank.options.connections = 0;
    const JobId blank_id = require_enqueue(manager, blank);
    ASSERT_TRUE(wait_state(manager, blank_id, DownloadState::completed));
    const std::vector<DownloadOptions> after_blank = captured->snapshot();
    ASSERT_FALSE(after_blank.empty());
    EXPECT_EQ(after_blank.back().user_agent, "FlowGet-Global/2.0");
    EXPECT_EQ(after_blank.back().connections, 12);
    ASSERT_TRUE(after_blank.back().proxy.has_value());
    EXPECT_EQ(*after_blank.back().proxy, "http://global-proxy.test:8080");

    // Shrinking the global layer and erasing optionals restores the built-in defaults.
    NetworkSettings cleared;
    require_ok(manager.set_network_settings(cleared));
    const DownloadOptions reset = run_plain_job(manager, captured, directory.path(), "reset");
    EXPECT_EQ(reset.user_agent, "FlowGet/0.1.0");
    EXPECT_EQ(reset.connections, 7);
    EXPECT_FALSE(reset.proxy.has_value());
    expect_retry(reset.retry, RetrySettings{});
    manager.stop();
}

TEST(DownloadManagerSettings, ProxyThreeStatesCombineJobAndGlobalLayers) {
    TempDir directory;
    ManagerOptions options = base_options(directory.path() / "proxy.db");
    auto captured = attach_capture(options);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    // Global absent (environment) + job absent -> unset.
    const DownloadOptions unset = run_plain_job(manager, captured, directory.path(), "unset");
    EXPECT_FALSE(unset.proxy.has_value());

    // Global empty = explicitly disabled; job unset inherits it; the empty value is engaged.
    NetworkSettings disabled;
    disabled.proxy = std::string{};
    require_ok(manager.set_network_settings(disabled));
    ASSERT_TRUE(manager.network_settings().proxy.has_value());
    EXPECT_TRUE(manager.network_settings().proxy->empty());
    const DownloadOptions inherited_disabled =
        run_plain_job(manager, captured, directory.path(), "inherited-disabled");
    ASSERT_TRUE(inherited_disabled.proxy.has_value());
    EXPECT_TRUE(inherited_disabled.proxy->empty());

    // Global set; a job with an explicitly empty proxy still disables it.
    require_ok(manager.set_network_settings(valid_settings()));
    NewJob job_disabled = make_new_job("job-disabled", utf8_path(directory.path() / "jd.bin"));
    job_disabled.options.proxy = std::string{};
    const JobId jd_id = require_enqueue(manager, job_disabled);
    ASSERT_TRUE(wait_state(manager, jd_id, DownloadState::completed));
    const DownloadOptions job_disabled_call = captured->snapshot().back();
    ASSERT_TRUE(job_disabled_call.proxy.has_value());
    EXPECT_TRUE(job_disabled_call.proxy->empty());

    // Job value wins over the global value.
    NewJob job_set = make_new_job("job-set", utf8_path(directory.path() / "js.bin"));
    job_set.options.proxy = "http://job-proxy.test:3128";
    const JobId js_id = require_enqueue(manager, job_set);
    ASSERT_TRUE(wait_state(manager, js_id, DownloadState::completed));
    const DownloadOptions job_set_call = captured->snapshot().back();
    ASSERT_TRUE(job_set_call.proxy.has_value());
    EXPECT_EQ(*job_set_call.proxy, "http://job-proxy.test:3128");

    // Global absent (environment) + job value -> the job value.
    NetworkSettings empty;
    require_ok(manager.set_network_settings(empty));
    NewJob job_only = make_new_job("job-only", utf8_path(directory.path() / "jo.bin"));
    job_only.options.proxy = "socks5://user:S3CR3T-xyz@proxy.test:1080";
    const JobId jo_id = require_enqueue(manager, job_only);
    ASSERT_TRUE(wait_state(manager, jo_id, DownloadState::completed));
    const DownloadOptions job_only_call = captured->snapshot().back();
    ASSERT_TRUE(job_only_call.proxy.has_value());
    EXPECT_EQ(*job_only_call.proxy, "socks5://user:S3CR3T-xyz@proxy.test:1080");
    manager.stop();
}

TEST(DownloadManagerSettings, SettingsPersistAcrossRestartAndInvalidBatchChangesNothing) {
    TempDir directory;
    const std::filesystem::path path = directory.path() / "restart.db";
    const NetworkSettings saved = valid_settings();
    {
        ManagerOptions options = base_options(path);
        options.default_connections = 3;
        auto captured = attach_capture(options);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        require_ok(manager.set_network_settings(saved));

        // One invalid field rejects the whole batch: the in-memory view and DB stay unchanged.
        NetworkSettings invalid = saved;
        invalid.connections = 65;
        invalid.proxy = "http://changed.test:9999";
        invalid.user_agent = "Changed/9";
        const DbResult rejected = manager.set_network_settings(invalid);
        ASSERT_FALSE(rejected.ok());
        EXPECT_EQ(rejected.error().code, DbErrorCode::invalid_argument);
        const NetworkSettings unchanged = manager.network_settings();
        EXPECT_EQ(unchanged.user_agent, saved.user_agent);
        EXPECT_EQ(unchanged.proxy, saved.proxy);
        EXPECT_EQ(unchanged.connections, saved.connections);
        manager.stop();
    }
    {
        ManagerOptions options = base_options(path);
        options.default_connections = 3;
        auto captured = attach_capture(options);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        const NetworkSettings loaded = manager.network_settings();
        EXPECT_EQ(loaded.user_agent, saved.user_agent);
        EXPECT_EQ(loaded.proxy, saved.proxy);
        EXPECT_EQ(loaded.connections, saved.connections);
        EXPECT_EQ(loaded.max_no_progress_attempts, saved.max_no_progress_attempts);
        EXPECT_EQ(loaded.base_backoff_ms, saved.base_backoff_ms);
        EXPECT_EQ(loaded.backoff_cap_ms, saved.backoff_cap_ms);
        EXPECT_EQ(loaded.stall_timeout_ms, saved.stall_timeout_ms);

        const DownloadOptions call = run_plain_job(manager, captured, directory.path(), "resumed");
        EXPECT_EQ(call.user_agent, "FlowGet-Global/2.0");
        ASSERT_TRUE(call.proxy.has_value());
        EXPECT_EQ(*call.proxy, "http://global-proxy.test:8080");
        EXPECT_EQ(call.connections, 12);
        EXPECT_EQ(call.retry.max_consecutive_no_progress_attempts, 9);
        EXPECT_EQ(call.retry.base_backoff, 700ms);
        EXPECT_EQ(call.retry.backoff_cap, 5000ms);
        EXPECT_EQ(call.retry.stall_timeout, 4321ms);
        manager.stop();
    }
}

TEST(DownloadManagerSettings, StartRejectsCorruptNetworkAndLogSettings) {
    TempDir directory;

    struct Case {
        const char* label;
        std::vector<std::pair<std::string, std::string>> entries;
    };

    std::vector<Case> cases = {
        {"ua-control", {{"net.user_agent", "bad\r\nX-Evil: 1"}}},
        {"proxy-scheme", {{"net.proxy", "ftp://bad.test:21"}}},
        {"proxy-garbage", {{"net.proxy", "not a proxy"}}},
        {"connections-zero", {{"net.connections", "0"}}},
        {"connections-high", {{"net.connections", "65"}}},
        {"connections-text", {{"net.connections", "abc"}}},
        {"attempts-zero", {{"retry.max_no_progress_attempts", "0"}}},
        {"attempts-high", {{"retry.max_no_progress_attempts", "21"}}},
        {"base-low", {{"retry.base_backoff_ms", "49"}}},
        {"base-high", {{"retry.base_backoff_ms", "60001"}}},
        {"cap-below-base", {{"retry.base_backoff_ms", "1000"}, {"retry.backoff_cap_ms", "999"}}},
        {"base-above-default-cap", {{"retry.base_backoff_ms", "40000"}}},
        {"cap-high", {{"retry.backoff_cap_ms", "600001"}}},
        {"stall-low", {{"retry.stall_timeout_ms", "999"}}},
        {"stall-high", {{"retry.stall_timeout_ms", "600001"}}},
        {"log-level-high", {{"log.level", "5"}}},
        {"log-level-text", {{"log.level", "abc"}}},
        {"log-max-low", {{"log.max_events", "99"}}},
        {"log-max-high", {{"log.max_events", "1000001"}}},
    };

    for (std::size_t index = 0; index < cases.size(); ++index) {
        SCOPED_TRACE(cases[index].label);
        const std::filesystem::path db_path =
            directory.path() / ("corrupt-" + std::to_string(index) + ".db");
        {
            std::unique_ptr<Database> database;
            const DbResult opened = Database::open(utf8_path(db_path), database);
            ASSERT_TRUE(opened.ok()) << opened.error().message;
            for (const auto& [key, value] : cases[index].entries) {
                flowget::db::Statement statement;
                ASSERT_TRUE(
                    database->prepare("INSERT INTO settings (key, value) VALUES (?, ?)", statement)
                        .ok());
                ASSERT_TRUE(statement.bind_text(1, key).ok());
                ASSERT_TRUE(statement.bind_text(2, value).ok());
                ASSERT_EQ(statement.step(), flowget::db::StepOutcome::done);
            }
        }
        ManagerOptions options = base_options(db_path);
        DownloadManager manager(std::move(options));
        const DbResult started = manager.start();
        ASSERT_FALSE(started.ok()) << cases[index].label;
        EXPECT_EQ(started.error().code, DbErrorCode::corrupt) << cases[index].label;
        EXPECT_FALSE(manager.is_running());
    }
}

TEST(DownloadManagerSettings, CustomOptionsProviderIsUsedAsIsDespiteGlobalAndJobOptions) {
    TempDir directory;
    ManagerOptions options = base_options(directory.path() / "custom.db");
    options.default_connections = 7;
    auto captured = attach_capture(options);
    std::atomic<int> provider_calls{0};
    options.options_provider = [&provider_calls](const flowget::DownloadJob& job) {
        provider_calls.fetch_add(1);
        DownloadOptions provided;
        provided.url = job.url;
        provided.output_path = job.output_path;
        provided.connections = 5;
        provided.user_agent = "Custom/1";
        return provided;
    };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    require_ok(manager.set_network_settings(valid_settings()));

    NewJob job = make_new_job("custom", utf8_path(directory.path() / "custom.bin"));
    job.options.user_agent = "FlowGet-Job/3.0";
    job.options.proxy = "http://job-proxy.test:3128";
    job.options.connections = 2;
    job.options.headers = {{"Authorization", "Bearer S3CR3T-xyz"}};
    const JobId id = require_enqueue(manager, job);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    EXPECT_EQ(provider_calls.load(), 1);

    const std::vector<DownloadOptions> calls = captured->snapshot();
    ASSERT_EQ(calls.size(), std::size_t{1});
    EXPECT_EQ(calls[0].user_agent, "Custom/1");
    EXPECT_EQ(calls[0].connections, 5);
    EXPECT_FALSE(calls[0].proxy.has_value());
    EXPECT_TRUE(calls[0].headers.empty());
    EXPECT_TRUE(calls[0].expected_sha256.empty());
    expect_retry(calls[0].retry, RetrySettings{});
    manager.stop();
}

} // namespace

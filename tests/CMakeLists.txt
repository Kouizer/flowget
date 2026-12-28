include(FetchContent)

# Pinned release: build machines are offline-capable after the first configure, and CI gets a
# reproducible dependency. Bump deliberately, never automatically.
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.17.0
    GIT_SHALLOW TRUE
    EXCLUDE_FROM_ALL)

set(gtest_force_shared_crt
    ON
    CACHE BOOL "" FORCE)
set(INSTALL_GTEST
    OFF
    CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(googletest)

find_package(Threads REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(SQLite3 REQUIRED)

add_executable(flowget_unit_tests
               unit/version_test.cpp
               unit/build_info_test.cpp
               unit/probe_parsing_test.cpp
               unit/storage_test.cpp
               unit/segment_planner_test.cpp
               unit/sha256_test.cpp
               unit/resume_state_test.cpp
               unit/resume_checkpoint_test.cpp
               unit/retry_policy_test.cpp
               unit/retry_wait_test.cpp
               unit/connection_budget_test.cpp
               unit/dynamic_splitter_test.cpp
               unit/rate_limiter_test.cpp
               unit/stall_guard_test.cpp
               unit/rate_limit_arg_test.cpp
               unit/get_switch_arg_test.cpp
               unit/get_args_test.cpp
               unit/queue_args_test.cpp
               unit/queue_progress_test.cpp
               unit/queue_run_test.cpp
               unit/probe_args_test.cpp
               unit/subcommand_help_test.cpp
               unit/error_test.cpp
               unit/hash_verifier_test.cpp
               unit/secret_mask_test.cpp
               unit/db_database_test.cpp
               unit/log_repository_test.cpp
               unit/db_migration_test.cpp
               unit/db_transaction_test.cpp
               unit/download_job_test.cpp
               unit/db_repository_test.cpp
               unit/settings_repository_test.cpp
               unit/db_recovery_test.cpp
               unit/db_crash_property_test.cpp
               unit/fake_runner_test.cpp
               unit/manager_simulation_test.cpp
               unit/manager_crash_recovery_test.cpp
               unit/download_manager_test.cpp
               unit/download_manager_maintenance_test.cpp
               unit/instance_lock_test.cpp
               unit/download_manager_rate_test.cpp
               unit/download_manager_schedule_test.cpp
               unit/download_manager_s9f2_test.cpp
               unit/download_manager_settings_test.cpp
               unit/download_manager_log_test.cpp
               unit/schedule_test.cpp
               soak/soak_content.cpp
               soak/soak_content_test.cpp
               soak/soak_harness_config.cpp
               soak/soak_harness_config_test.cpp
               soak/soak_sampler.cpp
               soak/soak_sampler_test.cpp
               soak/soak_server.cpp
               soak/soak_server_test.cpp
               support/temp_dir.cpp
               support/fake_runner.cpp
               support/crash_snapshot.cpp
               support/thread_count.cpp
               support/http_test_server.cpp
               ${PROJECT_SOURCE_DIR}/cli/src/get_args.cpp
               ${PROJECT_SOURCE_DIR}/cli/src/common_args.cpp
               ${PROJECT_SOURCE_DIR}/cli/src/probe_args.cpp
               ${PROJECT_SOURCE_DIR}/cli/src/queue_args.cpp
               ${PROJECT_SOURCE_DIR}/cli/src/queue_progress.cpp
               ${PROJECT_SOURCE_DIR}/cli/src/queue_run.cpp
               ${PROJECT_SOURCE_DIR}/cli/src/help_text.cpp
               ${PROJECT_SOURCE_DIR}/cli/src/exit_code.cpp)
target_link_libraries(flowget_unit_tests PRIVATE FlowGet::core GTest::gtest_main
                                                Threads::Threads)
if(WIN32)
    # The soak server unit tests run the in-process HttpTestServer (tests/support).
    target_link_libraries(flowget_unit_tests PRIVATE ws2_32)
endif()
# core/src is on the include path for the internal test seams that are not public API:
# resume_checkpoint.h (flush-before-publish invariant). Same idea as the integration target.
# cli/src holds the header-only argument parser; the core library never depends on the CLI.
target_include_directories(flowget_unit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                                      ${PROJECT_SOURCE_DIR}/core/src
                                                      ${PROJECT_SOURCE_DIR}/cli/src)

flowget_set_warnings(flowget_unit_tests)

# Integration tests run against the in-process test HTTP server (tests/support), so they need no
# network access and no external process. The port is chosen by the OS on loopback.
add_executable(flowget_integration_tests
               integration/single_stream_download_test.cpp
               integration/downloader_test.cpp
               integration/retry_integration_test.cpp
               integration/probe_test.cpp
               integration/storage_io_test.cpp
               integration/resume_store_test.cpp
               integration/segmented_engine_test.cpp
               integration/split_engine_test.cpp
               integration/dynamic_split_test.cpp
               integration/resume_download_test.cpp
               integration/stall_test.cpp
               integration/error_boundary_test.cpp
               integration/hash_integration_test.cpp
               integration/network_flags_test.cpp
               integration/proxy_test.cpp
               support/fake_proxy.cpp
               support/http_test_server.cpp
               support/temp_dir.cpp)
# core/src is on the include path for the internal test seams that are not public API: file_replace.h
# (atomic sidecar writes). Same idea as storage_detail.h, which is public only for tests.
target_include_directories(flowget_integration_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                                             ${PROJECT_SOURCE_DIR}/core/src)
target_link_libraries(flowget_integration_tests PRIVATE FlowGet::core GTest::gtest_main
                                                      Threads::Threads spdlog::spdlog)
if(WIN32)
    target_link_libraries(flowget_integration_tests PRIVATE ws2_32)
endif()

flowget_set_warnings(flowget_integration_tests)

# Standalone soak HTTP server (separate process for the soak harness). Shares the in-process
# HttpTestServer fixture and the soak content generator; linked against core only for Sha256.
add_executable(flowget_soak_server
               soak/soak_server.cpp
               soak/soak_server_main.cpp
               soak/soak_content.cpp
               soak/soak_sampler.cpp
               support/http_test_server.cpp
               support/thread_count.cpp)
target_include_directories(flowget_soak_server PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(flowget_soak_server PRIVATE FlowGet::core Threads::Threads)
if(WIN32)
    target_link_libraries(flowget_soak_server PRIVATE ws2_32)
endif()
flowget_set_warnings(flowget_soak_server)

# Soak harness: real DownloadManager + real libcurl runner + InstanceLock in one long-lived
# process. SQLite is linked for the separate read-only integrity_check / log queries.
add_executable(flowget_soak
               soak/soak_harness_main.cpp
               soak/soak_harness.cpp
               soak/soak_harness_config.cpp
               soak/soak_content.cpp
               soak/soak_sampler.cpp
               soak/soak_server.cpp
               support/thread_count.cpp)
target_include_directories(flowget_soak PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(flowget_soak PRIVATE FlowGet::core Threads::Threads SQLite3::SQLite3)
if(WIN32)
    target_link_libraries(flowget_soak PRIVATE ws2_32)
endif()
flowget_set_warnings(flowget_soak)

# Real-process soak tests: run flowget_soak_server + flowget_soak as child processes. Kept out of
# FLOWGET_BUILD_CLI so the soak gate exists in every build configuration.
add_executable(flowget_soak_smoke_tests
               integration/soak_smoke_test.cpp
               support/child_process.cpp
               support/temp_dir.cpp)
target_include_directories(flowget_soak_smoke_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(flowget_soak_smoke_tests PRIVATE FlowGet::core GTest::gtest_main
                                                         Threads::Threads SQLite3::SQLite3)
target_compile_definitions(
    flowget_soak_smoke_tests
    PRIVATE FLOWGET_SOAK_PATH="$<TARGET_FILE:flowget_soak>"
            FLOWGET_SOAK_SERVER_PATH="$<TARGET_FILE:flowget_soak_server>"
            FLOWGET_CLI_PATH="$<TARGET_FILE:flowget_soak>")
add_dependencies(flowget_soak_smoke_tests flowget_soak flowget_soak_server)
if(WIN32)
    target_link_libraries(flowget_soak_smoke_tests PRIVATE ws2_32)
endif()
flowget_set_warnings(flowget_soak_smoke_tests)

# Real-process tests: the CLI runs as a child process, so the Windows Ctrl+C handler and a killed
# transfer are exercised for real. FLOWGET_CLI_PATH is baked in at compile time because the test
# binary and the CLI share a build tree, which keeps the CTest entry free of environment plumbing.
if(FLOWGET_BUILD_CLI)
    add_executable(flowget_process_tests
                   integration/process_resume_test.cpp
                   integration/process_rate_limit_test.cpp
                   integration/process_dynamic_split_test.cpp
                   integration/process_error_exit_test.cpp
                   integration/process_hash_test.cpp
                   integration/process_network_test.cpp
                   integration/instance_lock_process_test.cpp
                   integration/queue_cli_test.cpp
                   integration/queue_run_cli_test.cpp
                   support/child_process.cpp
                   support/http_test_server.cpp
                   support/temp_dir.cpp)
    target_include_directories(flowget_process_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                                             ${PROJECT_SOURCE_DIR}/core/src)
    target_link_libraries(flowget_process_tests PRIVATE FlowGet::core GTest::gtest_main
                                                          Threads::Threads)
    target_compile_definitions(flowget_process_tests
                               PRIVATE FLOWGET_CLI_PATH="$<TARGET_FILE:flowget-cli>")
    add_dependencies(flowget_process_tests flowget-cli)
    if(WIN32)
        target_link_libraries(flowget_process_tests PRIVATE ws2_32)
    endif()

    flowget_set_warnings(flowget_process_tests)
endif()

# `gtest_discover_tests` runs the binary with `--gtest_output=json:<path>` after linking. GoogleTest
# opens that path with the ANSI code page, so a checkout below a non-ASCII directory (e.g.
# "Varsayılan Proje") fails the *build*. Register each suite as one CTest entry instead; GoogleTest
# still reports per-test results, and `--gtest_filter` is available for focused runs.
# See tasks/lessons.md (2026-11-14).
add_test(NAME flowget_unit_tests COMMAND flowget_unit_tests)
set_tests_properties(flowget_unit_tests PROPERTIES TIMEOUT 120)

add_test(NAME flowget_integration_tests COMMAND flowget_integration_tests)
# 600 s, not 300: the in-process server is instrumented under ASan/UBSan and TSan, so the throttled
# waits and hashing together almost double the wall clock. The suite was already ~270 s under ASan
# before S7c; the dynamic-split tests add ~90 s. This is a watchdog, not a test threshold.
set_tests_properties(flowget_integration_tests
                     PROPERTIES TIMEOUT 600 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

# Separate entry: a failure here is a real-process/console problem, not an engine regression, and
# the 300 s budget covers the state-based waits (60 s) plus both runs.
if(FLOWGET_BUILD_CLI)
    add_test(NAME flowget_process_tests COMMAND flowget_process_tests)
    set_tests_properties(flowget_process_tests
                         PROPERTIES TIMEOUT 300 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endif()

# Soak analyzer unit tests (Python standard library only; no extra dependency). If no interpreter
# is available the entry is skipped and the script can still be run manually (documented in
# scripts/soak/analyze.py).
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME soak_analyzer_tests
             COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/soak/test_analyze.py)
    set_tests_properties(soak_analyzer_tests PROPERTIES TIMEOUT 120)
    add_test(NAME soak_supervisor_tests
             COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/soak/test_supervisor.py)
    set(FLOWGET_SOAK_SUPERVISOR_ENV
        "FLOWGET_SOAK_PATH=$<TARGET_FILE:flowget_soak>;FLOWGET_SOAK_SERVER_PATH=$<TARGET_FILE:flowget_soak_server>")
    set_tests_properties(soak_supervisor_tests
                         PROPERTIES TIMEOUT 240
                                    ENVIRONMENT "${FLOWGET_SOAK_SUPERVISOR_ENV}")
endif()

# Soak smoke (event-based --jobs 150, no fixed duration): watchdog only.
add_test(NAME soak_smoke
         COMMAND flowget_soak_smoke_tests --gtest_filter=SoakSmoke.Jobs150)
set_tests_properties(soak_smoke
                     PROPERTIES TIMEOUT 300 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME soak_harness_process_tests
         COMMAND flowget_soak_smoke_tests
                 --gtest_filter=SoakSmoke.*-SoakSmoke.Jobs150)
set_tests_properties(soak_harness_process_tests
                     PROPERTIES TIMEOUT 300 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

# SQLite keeps the WAL index in the shared-memory mapping that all connections of one process share;
# it serialises the accesses with OS file locks, which TSan cannot see. Without the suppressions the
# two-connection test reports a race inside sqlite3.c even though SQLite is holding its own locks.
# tests/tsan.supp documents each entry and keeps the list narrow (no FlowGet source file). The
# presets inject the sanitizer through CMAKE_CXX_FLAGS, so the flag is the only reliable marker.
# Suppression matching needs resolved function names, so the TSan runtime must find
# llvm-symbolizer (TSAN_SYMBOLIZER_PATH when it is not at the compiler's default path).
if(CMAKE_CXX_FLAGS MATCHES "fsanitize=thread")
    set(FLOWGET_TSAN_SUPPRESSIONS "TSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tests/tsan.supp")
    foreach(flowget_test flowget_unit_tests flowget_integration_tests flowget_process_tests
                         soak_smoke soak_harness_process_tests)
        if(TEST ${flowget_test})
            set_tests_properties(${flowget_test} PROPERTIES ENVIRONMENT
                                                             "${FLOWGET_TSAN_SUPPRESSIONS}")
        endif()
    endforeach()
    # The supervisor test spawns the TSan harness in a child process, so it needs the SQLite WAL
    # suppressions too, alongside the binary paths its Python process already uses.
    if(TEST soak_supervisor_tests)
        set_tests_properties(soak_supervisor_tests PROPERTIES ENVIRONMENT
                                                              "${FLOWGET_SOAK_SUPERVISOR_ENV};${FLOWGET_TSAN_SUPPRESSIONS}")
    endif()
endif()

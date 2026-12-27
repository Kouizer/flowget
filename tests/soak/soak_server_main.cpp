// Standalone soak HTTP server process. Built on tests/support/http_test_server; behaviour and file
// identity come from the URL query (see soak_server.h). Writes its own diagnostic RSS/handle CSV
// and a port file so the supervisor can find the listening port.
#include "soak/soak_sampler.h"
#include "soak/soak_server.h"
#include "support/http_test_server.h"

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

namespace {

volatile std::sig_atomic_t g_stop = 0;

extern "C" void handle_signal(int) {
    g_stop = 1;
}

std::int64_t wall_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

void write_server_samples(std::ofstream& csv, const flowget::soak::ProcessMetrics& metrics) {
    csv << wall_ms() << ',' << metrics.mem_bytes << ',' << metrics.working_set_bytes << ','
        << metrics.rss_anon_bytes << ',' << metrics.handle_count << '\n';
    csv.flush();
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path out_dir;
    double sample_sec = 30.0;
    for (int index = 1; index < argc; ++index) {
        const std::string arg = argv[index];
        if (arg == "--out" && index + 1 < argc) {
            out_dir = argv[++index];
        } else if (arg == "--sample-sec" && index + 1 < argc) {
            sample_sec = std::strtod(argv[++index], nullptr);
        } else {
            std::cerr << "usage: flowget_soak_server --out <dir> [--sample-sec <seconds>]\n";
            return 2;
        }
    }
    if (out_dir.empty()) {
        std::cerr << "--out is required\n";
        return 2;
    }
    if (sample_sec <= 0.0) {
        sample_sec = 30.0;
    }

    std::error_code error;
    std::filesystem::create_directories(out_dir, error);
    if (error) {
        std::cerr << "cannot create out dir\n";
        return 2;
    }

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif

    flowget::soak::SoakHandler handler;
    flowget::test::HttpTestServer server(
        [&handler](const flowget::test::Request& request) { return handler.handle(request); });

    const std::filesystem::path port_file = out_dir / "server_port.txt";
    {
        std::ofstream port_stream(port_file, std::ios::out | std::ios::trunc);
        port_stream << server.port() << '\n';
        port_stream.flush();
    }
    std::cout << "SOAK_SERVER_READY port=" << server.port() << '\n';
    std::cout.flush();

    const std::filesystem::path samples_path = out_dir / "server_samples.csv";
    const bool is_new = flowget::soak::file_size_bytes(samples_path) == 0;
    std::ofstream csv(samples_path, std::ios::out | std::ios::app | std::ios::binary);
    if (is_new) {
        csv << "wall_ms,mem_bytes,working_set_bytes,rss_anon_bytes,handle_count\n";
        csv.flush();
    }

    const auto period = std::chrono::milliseconds(static_cast<std::int64_t>(sample_sec * 1000.0));
    auto next = std::chrono::steady_clock::now() + period;
    while (g_stop == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (std::chrono::steady_clock::now() >= next) {
            write_server_samples(csv, flowget::soak::read_process_metrics());
            next += period;
            const auto now = std::chrono::steady_clock::now();
            if (next < now) {
                next = now + period;
            }
        }
    }
    return 0;
}

#ifndef FLOWGET_CLI_HELP_TEXT_H
#define FLOWGET_CLI_HELP_TEXT_H

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace flowget::cli {

// One source of truth for `get --help` / `probe --help`. The arrays list exactly the spellings the
// argument parsers accept (plus -h/--help); the renderer below turns them into the aligned text,
// and the unit tests compare the same table against the parser's known flags.
struct FlagHelp {
    std::string_view spelling;
    std::string_view description;
};

// Parse-side view of the same flags: one row per accepted spelling (aliases repeat the id). Keeping
// it next to the help table means a new flag has one obvious place to be registered, and the
// parsers become a small lookup + one handler per id instead of a long if/else chain.
enum class GetFlagId {
    help,
    output,
    connections,
    no_resume,
    no_dynamic_split,
    rate_limit,
    sha256,
    user_agent,
    header,
    referer,
    cookie,
    proxy,
    verbose,
};

enum class ProbeFlagId {
    help,
    user_agent,
    header,
    referer,
    cookie,
    proxy,
    verbose,
};

struct GetFlagName {
    std::string_view spelling;
    GetFlagId id;
};

struct ProbeFlagName {
    std::string_view spelling;
    ProbeFlagId id;
};

inline constexpr std::array<GetFlagName, 16> kGetFlagNames = {{
    {"-h", GetFlagId::help},
    {"--help", GetFlagId::help},
    {"-o", GetFlagId::output},
    {"--output", GetFlagId::output},
    {"--connections", GetFlagId::connections},
    {"--no-resume", GetFlagId::no_resume},
    {"--no-dynamic-split", GetFlagId::no_dynamic_split},
    {"--rate-limit", GetFlagId::rate_limit},
    {"--sha256", GetFlagId::sha256},
    {"--user-agent", GetFlagId::user_agent},
    {"-H", GetFlagId::header},
    {"--header", GetFlagId::header},
    {"--referer", GetFlagId::referer},
    {"--cookie", GetFlagId::cookie},
    {"--proxy", GetFlagId::proxy},
    {"--verbose", GetFlagId::verbose},
}};

inline constexpr std::array<ProbeFlagName, 8> kProbeFlagNames = {{
    {"-h", ProbeFlagId::help},
    {"--help", ProbeFlagId::help},
    {"--user-agent", ProbeFlagId::user_agent},
    {"--header", ProbeFlagId::header},
    {"--referer", ProbeFlagId::referer},
    {"--cookie", ProbeFlagId::cookie},
    {"--proxy", ProbeFlagId::proxy},
    {"--verbose", ProbeFlagId::verbose},
}};

[[nodiscard]] constexpr std::optional<GetFlagId> lookup_get_flag(std::string_view arg) {
    for (const GetFlagName& candidate : kGetFlagNames) {
        if (candidate.spelling == arg) {
            return candidate.id;
        }
    }
    return std::nullopt;
}

[[nodiscard]] constexpr std::optional<ProbeFlagId> lookup_probe_flag(std::string_view arg) {
    for (const ProbeFlagName& candidate : kProbeFlagNames) {
        if (candidate.spelling == arg) {
            return candidate.id;
        }
    }
    return std::nullopt;
}

inline constexpr std::array<FlagHelp, 13> kGetFlags = {{
    {"-o, --output <file>", "Destination path (UTF-8)"},
    // -H is the short alias shared with `queue add` (S9f1, common_args.h).
    {"--connections <n>",
     "Concurrent connections, 1-64 (default: 8); 1 skips probing and downloads over "
     "a single stream"},
    {"--no-resume", "Ignore a .flowget sidecar and download from zero"},
    {"--no-dynamic-split", "Disable dynamic segment splitting (debugging/A-B only)"},
    {"--rate-limit <rate>",
     "Cap the total download speed: bytes/s, or with a K, M or G suffix (1024-based, "
     "e.g. 512K, 2M); 0 means unlimited (default)"},
    {"--user-agent <ua>", "User-Agent header (default: FlowGet/0.1.0)"},
    {"-H, --header \"Name: v\"", "Extra request header; repeatable"},
    {"--referer <url>", "Referer request header; same as --header \"Referer: <url>\""},
    {"--cookie <data>", "Cookie request header, e.g. \"a=b; c=d\" (no cookie jar)"},
    {"--proxy <url>",
     "Proxy for every request: http, https, socks4(a) or socks5(h); an empty value disables "
     "proxying. Without it http_proxy, https_proxy and NO_PROXY apply"},
    {"--verbose",
     "Print the resolved options, request header names (secret values masked) and the summary "
     "to stderr"},
    {"--sha256 <hex>",
     "Verify the finished file against this SHA-256 (64 hex digits); a mismatch exits with "
     "code 3"},
    {"-h, --help", "Print this help and exit"},
}};

inline constexpr std::array<FlagHelp, 7> kProbeFlags = {{
    {"--user-agent <ua>", "User-Agent header (default: FlowGet/0.1.0)"},
    {"--header \"Name: v\"", "Extra request header; repeatable"},
    {"--referer <url>", "Referer request header; same as --header \"Referer: <url>\""},
    {"--cookie <data>", "Cookie request header, e.g. \"a=b; c=d\" (no cookie jar)"},
    {"--proxy <url>",
     "Proxy for every request: http, https, socks4(a) or socks5(h); an empty value disables "
     "proxying. Without it http_proxy, https_proxy and NO_PROXY apply"},
    {"--verbose", "Print the resolved options and request header names (secrets masked) to stderr"},
    {"-h, --help", "Print this help and exit"},
}};

// S9f1 queue help tables. `queue run` is deliberately absent from every queue help text (S9f2).
inline constexpr std::array<FlagHelp, 2> kQueueDbFlags = {{
    {"--db <path>", "Kuyruk veritabanı yolu (varsayılan: kullanıcı profili)"},
    {"-h, --help", "Bu yardımı yazdır ve çık"},
}};

inline constexpr std::array<FlagHelp, 12> kQueueAddFlags = {{
    {"-o, --output <file>", "Çıktı dosyası (zorunlu; göreli yol mutlak yola çevrilir)"},
    {"--priority <n>", "İş önceliği (varsayılan 0)"},
    {"--connections <n>", "Eşzamanlı bağlantı sayısı, 1-64"},
    {"--rate-limit <rate>",
     "İşe bağlı hız sınırı: bayt/sn veya K, M, G soneki (1024 tabanlı, ör. 512K, 2M); 0 = "
     "sınırsız"},
    {"--sha256 <hex>", "Beklenen SHA-256 (64 onaltılık basamak)"},
    {"--user-agent <ua>", "User-Agent başlığı"},
    {"-H, --header \"Name: v\"", "Ek istek başlığı; tekrarlanabilir"},
    {"--referer <url>", "Referer başlığı"},
    {"--cookie <data>", "Cookie başlığı"},
    {"--proxy <url>", "Proxy URL'si; \"\" proxy'yi kapatır"},
    {"--db <path>", "Kuyruk veritabanı yolu (varsayılan: kullanıcı profili)"},
    {"-h, --help", "Bu yardımı yazdır ve çık"},
}};

inline constexpr std::array<FlagHelp, 3> kQueueListFlags = {{
    {"--state <name>",
     "Yalnız bu durumdaki işleri göster (queued, running, paused, completed, "
     "failed, cancelled)"},
    {"--db <path>", "Kuyruk veritabanı yolu (varsayılan: kullanıcı profili)"},
    {"-h, --help", "Bu yardımı yazdır ve çık"},
}};

inline constexpr std::array<FlagHelp, 2> kQueueShowFlags = {{
    {"--db <path>", "Kuyruk veritabanı yolu (varsayılan: kullanıcı profili)"},
    {"-h, --help", "Bu yardımı yazdır ve çık"},
}};

inline constexpr std::array<FlagHelp, 3> kQueueCancelFlags = {{
    {"--delete-partial", "İşin çıktı dosyasını ve .flowget yan dosyasını da sil"},
    {"--db <path>", "Kuyruk veritabanı yolu (varsayılan: kullanıcı profili)"},
    {"-h, --help", "Bu yardımı yazdır ve çık"},
}};

inline constexpr std::array<FlagHelp, 3> kQueueRemoveFlags = {{
    {"--delete-files", "İşin çıktı dosyasını ve .flowget yan dosyasını da sil"},
    {"--db <path>", "Kuyruk veritabanı yolu (varsayılan: kullanıcı profili)"},
    {"-h, --help", "Bu yardımı yazdır ve çık"},
}};

// S9f2 `queue run`. The flag table is the renderer's single source and mirrors the parser.
inline constexpr std::array<FlagHelp, 5> kQueueRunFlags = {{
    {"--max-concurrent <n>", "Bu çalıştırma için eşzamanlı iş sayısı, 1-64 (kalıcı ayar yazılmaz)"},
    {"--keep-running", "Kuyruk boşalsa veya engellense de Ctrl+C'ye kadar bekle"},
    {"--no-progress", "İlerleme satırını kapat (çıkış özeti yine yazılır)"},
    {"--db <path>", "Kuyruk veritabanı yolu (varsayılan: kullanıcı profili)"},
    {"-h, --help", "Bu yardımı yazdır ve çık"},
}};

// Both texts end with a newline. `program_name` is the argv[0] basename-ish label the top-level
// usage already prints ("flowget-cli").
std::string get_help_text(std::string_view program_name);
std::string probe_help_text(std::string_view program_name);
std::string queue_help_text(std::string_view program_name);
std::string queue_add_help_text(std::string_view program_name);
std::string queue_list_help_text(std::string_view program_name);
std::string queue_show_help_text(std::string_view program_name);
std::string queue_run_help_text(std::string_view program_name);
// `command` is one of pause, resume, cancel or remove.
std::string queue_id_help_text(std::string_view program_name, std::string_view command);

} // namespace flowget::cli

#endif /* FLOWGET_CLI_HELP_TEXT_H */

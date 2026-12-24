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

namespace {

constexpr std::string_view kQueueExitCodes =
    "\n"
    "Çıkış kodları:\n"
    "  0    başarı\n"
    "  1    işlem hatası (olmayan iş, geçersiz geçiş veya G/Ç hatası)\n"
    "  2    kullanım hatası\n"
    "  4    kuyruk meşgul (başka bir süreç kilidi tutuyor)\n";

constexpr std::string_view kQueueRunExitCodes =
    "\n"
    "Çıkış kodları:\n"
    "  0    başarı\n"
    "  1    işlem hatası (başarısız iş veya engelli kuyruk)\n"
    "  2    kullanım hatası\n"
    "  4    kuyruk meşgul (başka bir süreç kilidi tutuyor)\n"
    "  130  Ctrl+C ile kesildi (yarım işler kuyrukta kalır)\n";

constexpr std::string_view kQueueBusyNote =
    "\n"
    "Kuyruk kilidi her komuttan önce alınır. Çalışan bir kuyruk süreci varken başka bir\n"
    "süreçten pause/cancel/remove yapılamaz; komutlar 'kuyruk meşgul' (çıkış 4) döner.\n";

} // namespace

std::string queue_help_text(std::string_view program_name) {
    std::string text;
    append_program(text, program_name, " queue <command> [options]");
    text += "\n"
            "Kuyruk veritabanındaki indirme işlerini çevrimdışı yönetir.\n"
            "\n"
            "Komutlar:\n"
            "  add <url> -o <file>   Yeni bir iş ekle\n"
            "  list [--state <ad>]   İşleri listele (URL ve sorgu değerleri maskeli)\n"
            "  show <id>             Bir işi ve işe bağlı seçeneklerini göster\n"
            "  pause <id>            İşi duraklat\n"
            "  resume <id>           Duraklatılmış/başarısız işi yeniden kuyruğa al\n"
            "  cancel <id>           İşi iptal et (--delete-partial: dosyaları da sil)\n"
            "  remove <id>           İşi kuyruktan kaldır (--delete-files: dosyaları da sil)\n"
            "  run [options]         Kuyruktaki işleri çalıştır (Ctrl+C: duraklat)\n"
            "\n"
            "Global seçenekler:\n";
    append_flags(text, kQueueDbFlags.data(), kQueueDbFlags.size());
    text += kQueueExitCodes;
    text += kQueueBusyNote;
    text += "\nHer alt komut için '";
    text += program_name;
    text += " queue <command> --help' kullanın.\n";
    text += "\nÖrnek:\n  ";
    text += program_name;
    text += " queue add https://example.org/file.iso -o file.iso\n";
    return text;
}

std::string queue_add_help_text(std::string_view program_name) {
    std::string text;
    append_program(text, program_name, " queue add <url> -o <file> [options]");
    text += "\n"
            "Kuyruğa yeni bir iş ekler. Sunucuya bağlanmaz; çıktı yolu göreliyse mutlak yola\n"
            "çevrilerek saklanır.\n"
            "\n"
            "Options:\n";
    append_flags(text, kQueueAddFlags.data(), kQueueAddFlags.size());
    text += kQueueExitCodes;
    return text;
}

std::string queue_list_help_text(std::string_view program_name) {
    std::string text;
    append_program(text, program_name, " queue list [--state <ad>] [--db <path>]");
    text += "\n"
            "Kuyruktaki işleri listeler. Bu komut veritabanını değiştirmez. Çalışan (running)\n"
            "bir satır görülürse çökme artığı olabilir; kilit boşta olduğu için satır 'running*'\n"
            "olarak işaretlenir.\n"
            "\n"
            "Options:\n";
    append_flags(text, kQueueListFlags.data(), kQueueListFlags.size());
    text += kQueueExitCodes;
    return text;
}

std::string queue_run_help_text(std::string_view program_name) {
    std::string text;
    append_program(text,
                   program_name,
                   " queue run [--db <path>] [--max-concurrent N] [--keep-running] "
                   "[--no-progress]");
    text += "\n"
            "Kuyruktaki işleri çalıştırır. Kilit çalıştırma boyunca tutulur; bu sırada\n"
            "diğer queue komutları 4 ile çıkar. Ctrl+C çalışanları iptal eder, yarım işler\n"
            "kuyruğa (queued) döner ve yan dosyalar korunur; tekrar 'queue run' devam eder.\n"
            "\n"
            "Options:\n";
    append_flags(text, kQueueRunFlags.data(), kQueueRunFlags.size());
    text += kQueueRunExitCodes;
    text += "\nÖrnek:\n  ";
    text += program_name;
    text += " queue run --max-concurrent 2\n";
    return text;
}

std::string queue_show_help_text(std::string_view program_name) {
    std::string text;
    append_program(text, program_name, " queue show <id> [--db <path>]");
    text += "\n"
            "Bir işi ve işe bağlı seçeneklerini gösterir; hassas başlık değerleri ve URL\n"
            "kimlik bilgileri maskelenir. Bu komut veritabanını değiştirmez.\n"
            "\n"
            "Options:\n";
    append_flags(text, kQueueShowFlags.data(), kQueueShowFlags.size());
    text += kQueueExitCodes;
    return text;
}

std::string queue_id_help_text(std::string_view program_name, std::string_view command) {
    const bool is_cancel = command == "cancel";
    const bool is_remove = command == "remove";
    std::string usage = " queue ";
    usage += command;
    usage += " <id>";
    if (is_cancel) {
        usage += " [--delete-partial]";
    } else if (is_remove) {
        usage += " [--delete-files]";
    }
    usage += " [--db <path>]";

    std::string description;
    if (command == "pause") {
        description = "İşi duraklatır (queued veya running).";
    } else if (command == "resume") {
        description = "Duraklatılmış veya başarısız işi yeniden kuyruğa alır.";
    } else if (is_cancel) {
        description = "İşi iptal eder; --delete-partial çıktı ve yan dosyaları da siler.";
    } else {
        description = "İşi kuyruktan kaldırır; --delete-files çıktı ve yan dosyaları da siler.";
    }

    std::string text;
    append_program(text, program_name, usage);
    text += "\n";
    text += description;
    text += "\n\nOptions:\n";
    if (is_cancel) {
        append_flags(text, kQueueCancelFlags.data(), kQueueCancelFlags.size());
    } else if (is_remove) {
        append_flags(text, kQueueRemoveFlags.data(), kQueueRemoveFlags.size());
    } else {
        append_flags(text, kQueueDbFlags.data(), kQueueDbFlags.size());
    }
    text += kQueueExitCodes;
    text += kQueueBusyNote;
    return text;
}

} // namespace flowget::cli

#include <flowget/db/database.h>

namespace flowget::db {

// S9a ships schema v1; S9b appends v2 (extra job columns). The list is deliberately empty in the
// red-first phase so every migration test fails for the right reason.
std::span<const Migration> default_migrations() noexcept {
    return {};
}

} // namespace flowget::db

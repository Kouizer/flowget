#include "exit_code.h"

namespace flowget::cli {

// No `default:`: a new ErrorCode must be classified here explicitly. Note that `invalid_argument`
// from the core (a malformed URL) is 1, not 2: exit code 2 belongs to the argument parser only.
int exit_code_for(ErrorCode code) {
    switch (code) {
    case ErrorCode::ok:
        return 0;
    case ErrorCode::cancelled:
        // 128 + SIGINT, the shell convention for "terminated by Ctrl+C".
        return 130;
    case ErrorCode::checksum_mismatch:
        // The post-download S8c gate kept the file for inspection.
        return 3;
    case ErrorCode::invalid_argument:
    case ErrorCode::out_of_memory:
    case ErrorCode::not_found:
    case ErrorCode::unsupported:
    case ErrorCode::io:
    case ErrorCode::network:
    case ErrorCode::range_not_supported:
    case ErrorCode::internal:
        return 1;
    }
    return 1; // unreachable: the switch covers every ErrorCode value
}

} // namespace flowget::cli

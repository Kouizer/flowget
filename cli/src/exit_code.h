#ifndef FLOWGET_CLI_EXIT_CODE_H
#define FLOWGET_CLI_EXIT_CODE_H

#include <flowget/error.h>

namespace flowget::cli {

// Process exit codes (S8 plan §2.3, S9f1): 0 success, 1 download/probe/queue operation failure,
// 2 usage error (the argument parser, not this table), 3 checksum mismatch (S8c gate),
// 4 queue busy (another process holds the advisory InstanceLock), 130 Ctrl+C.
// `invalid_argument` from the core (e.g. a malformed URL) stays 1: only the parser produces 2.
inline constexpr int kExitCodeQueueBusy = 4;

int exit_code_for(ErrorCode code);

} // namespace flowget::cli

#endif /* FLOWGET_CLI_EXIT_CODE_H */

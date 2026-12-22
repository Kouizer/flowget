#ifndef FLOWGET_CLI_QUEUE_COMMAND_H
#define FLOWGET_CLI_QUEUE_COMMAND_H

#include <string>
#include <vector>

namespace flowget::cli {

// Runs one `queue` invocation (args includes the program and "queue") and returns the exit code.
int run_queue(const std::vector<std::string>& args);

} // namespace flowget::cli

#endif /* FLOWGET_CLI_QUEUE_COMMAND_H */

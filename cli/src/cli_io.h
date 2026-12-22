#ifndef FLOWGET_CLI_IO_H
#define FLOWGET_CLI_IO_H

#include <cstdio>
#include <string_view>

namespace flowget::cli {

inline constexpr std::string_view kProgramName = "flowget-cli";

void print_usage(std::FILE* out);
void print_error(std::string_view message);

} // namespace flowget::cli

#endif /* FLOWGET_CLI_IO_H */

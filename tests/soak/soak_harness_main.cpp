#include "soak/soak_harness.h"

#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    std::vector<std::string> arguments;
    arguments.reserve(static_cast<std::size_t>(argc > 0 ? argc - 1 : 0));
    for (int index = 1; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }
    flowget::soak::HarnessOptions options;
    std::string error;
    if (!flowget::soak::parse_harness_options(arguments, options, error)) {
        std::cerr << "flowget_soak: " << error << '\n';
        return 2;
    }
    const int code = flowget::soak::run_harness(options, error);
    if (code != 0) {
        std::cerr << "flowget_soak: " << error << '\n';
    }
    return code;
}

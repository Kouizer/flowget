#ifndef FLOWGET_SOAK_HARNESS_H
#define FLOWGET_SOAK_HARNESS_H

#include "soak/soak_harness_config.h"

#include <string>

namespace flowget::soak {

// Runs one harness incarnation. Returns 0 on a clean run (including runs where the injected fault
// produced an expected mismatch), 2 on argument/environment errors and 3 on lock/DB/internal
// failures. `error` is filled for non-zero exits and never contains request header values.
int run_harness(const HarnessOptions& options, std::string& error);

} // namespace flowget::soak

#endif /* FLOWGET_SOAK_HARNESS_H */

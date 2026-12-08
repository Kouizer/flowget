#ifndef FLOWGET_CLI_GET_SWITCH_ARG_H
#define FLOWGET_CLI_GET_SWITCH_ARG_H

#include <string_view>

namespace flowget::cli {

// Applies one valueless `get` switch to the resolved option flags. Kept header-only so the
// spellings have a unit test without moving the whole argument loop; the wider parser refactor
// belongs to S8. Returns false when `arg` is not a switch handled here and leaves both flags
// untouched.
inline bool apply_get_switch(std::string_view arg, bool& resume, bool& dynamic_split) {
    if (arg == "--no-resume") {
        resume = false;
        return true;
    }
    if (arg == "--no-dynamic-split") {
        // Debugging/A-B only (S7 plan §2.10): the default path keeps using the DynamicSplitter.
        dynamic_split = false;
        return true;
    }
    return false;
}

} // namespace flowget::cli

#endif /* FLOWGET_CLI_GET_SWITCH_ARG_H */

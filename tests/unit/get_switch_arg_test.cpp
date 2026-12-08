#include "get_switch_arg.h"

#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::cli::apply_get_switch;

TEST(GetSwitchArg, NoResumeClearsResumeOnly) {
    bool resume = true;
    bool dynamic_split = true;
    EXPECT_TRUE(apply_get_switch("--no-resume", resume, dynamic_split));
    EXPECT_FALSE(resume);
    EXPECT_TRUE(dynamic_split);
}

TEST(GetSwitchArg, NoDynamicSplitClearsDynamicSplitOnly) {
    bool resume = true;
    bool dynamic_split = true;
    EXPECT_TRUE(apply_get_switch("--no-dynamic-split", resume, dynamic_split));
    EXPECT_TRUE(resume);
    EXPECT_FALSE(dynamic_split);
}

TEST(GetSwitchArg, RejectsEverythingElseAndLeavesFlagsUntouched) {
    const std::vector<std::string_view> rejected = {
        "",                     // empty
        "--dynamic-split",      // the positive spelling is not a flag
        "--no_dynamic_split",   // underscore, not dash
        "no-dynamic-split",     // no leading dashes
        "-no-dynamic-split",    // one dash
        "--no-dynamic-split=1", // valueless switch, no assignment
        "--no-resume=1",        // same for the existing switch
        "--no-resume-",         // prefix only
        "--no-dynamic",         // prefix only
    };

    for (const std::string_view text : rejected) {
        bool resume = true;
        bool dynamic_split = true;
        EXPECT_FALSE(apply_get_switch(text, resume, dynamic_split)) << "'" << text << "'";
        EXPECT_TRUE(resume) << "'" << text << "'";
        EXPECT_TRUE(dynamic_split) << "'" << text << "'";
    }
}

} // namespace

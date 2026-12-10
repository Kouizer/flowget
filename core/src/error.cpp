#include <flowget/error.h>

namespace flowget {

const char* error_code_name(ErrorCode /*code*/) {
    return "unknown";
}

flowget_status to_flowget_status(ErrorCode /*code*/) {
    return FLOWGET_STATUS_UNKNOWN;
}

ErrorCode classify(const DownloadSummary& /*summary*/) {
    return ErrorCode::internal;
}

ErrorCode classify(const ProbeResult& /*result*/) {
    return ErrorCode::internal;
}

std::string describe_error(const DownloadSummary& /*summary*/) {
    return {};
}

std::string describe_error(const ProbeResult& /*result*/) {
    return {};
}

} // namespace flowget

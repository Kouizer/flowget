#ifndef FLOWGET_RETRY_INPUT_H
#define FLOWGET_RETRY_INPUT_H

// Internal glue: the single place that turns a transport/HTTP result into the RetryPolicy input.
// Both the probe and the single-stream engine use it so the S6 classification table (§3) cannot
// drift between call sites. It is not installed: retry_policy.h is the public surface.

#include <flowget/http_client.h>
#include <flowget/retry_policy.h>

namespace flowget::detail {

// The transport already mapped the curl code onto HttpError, so the policy taxonomy is the primary
// input. The raw curl code is kept because classify() consults it when the transport had no more
// specific error (e.g. a Multi handle failure). `prior_success` and `cancel` belong to the
// download.
inline RetryInput
make_retry_input(const HttpResult& result, bool prior_success, bool cancel) noexcept {
    RetryInput input;
    input.error = result.error;
    input.status = result.response.status;
    input.curl_code = result.curl_code;
    input.prior_success = prior_success;
    input.cancel = cancel;
    return input;
}

} // namespace flowget::detail

#endif /* FLOWGET_RETRY_INPUT_H */

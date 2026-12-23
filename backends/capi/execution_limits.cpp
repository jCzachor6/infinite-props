#include "CheckedBoundary.hpp"
#include "Handles.hpp"

extern "C" {
iprop_status_ex iprop_execution_limits_ex_init(iprop_execution_limits_ex* out, uint32_t capacity) {
    using namespace iprop::capi;
    if (!out || capacity < sizeof(uint32_t)) return IPROP_EX_E_ARGUMENT;
    const iprop_execution_limits_ex defaults{};
    writeField(out, capacity, 0, capacity);
#define ZERO(field) writeField(out, capacity, offsetof(iprop_execution_limits_ex, field), defaults.field)
    ZERO(flags); ZERO(cancellation); ZERO(poll); ZERO(poll_context);
    ZERO(parallel); ZERO(parallel_context); ZERO(threads);
#undef ZERO
    return IPROP_EX_OK;
}

iprop_status_ex iprop_cancellation_create(iprop_cancellation** out, iprop_error_ex* error) {
    using namespace iprop::capi;
    ErrorContext context{iprop::ErrorStage::Arguments};
    return checkedBoundary(error, out, sizeof(iprop_cancellation*), context, [&] {
        if (!out) return CallOutcome::argument("cancellation output is null");
        auto token = std::make_unique<iprop_cancellation>();
        *out = token.release();
        return CallOutcome{};
    });
}
void iprop_cancellation_cancel(iprop_cancellation* token) { if (token) token->token->cancel(); }
uint32_t iprop_cancellation_is_cancelled(const iprop_cancellation* token) { return token && token->token->cancelled() ? 1 : 0; }
void iprop_cancellation_free(iprop_cancellation* token) { delete token; }

} // extern "C"

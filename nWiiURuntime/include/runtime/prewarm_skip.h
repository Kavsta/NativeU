#pragma once
// NWIIU_PREWARM_SKIP_LOG=1: one PREWARM-SKIP line per skipped prewarm record, with the reason.
namespace nwii::runtime {

// Enabled by any non-empty value other than "0" (unset = off).
inline bool prewarm_skip_log_enabled(const char* env) {
    return env != nullptr && env[0] != '\0' && !(env[0] == '0' && env[1] == '\0');
}

// Why a record was not built (the first failing condition).
inline const char* prewarm_skip_reason(bool have_index, bool vs_id_zero, bool ps_id_zero, bool vs_resolved) {
    return !have_index ? "no_index"
         : vs_id_zero ? "no_vs_id"
         : ps_id_zero ? "no_ps_id"
         : !vs_resolved ? "unresolved_vs_index"
                        : "unresolved_vs_or_ps";
}

}  // namespace nwii::runtime

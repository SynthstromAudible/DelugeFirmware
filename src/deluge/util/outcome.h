#pragma once

#include "base/notify/outcome.h"
#include "definitions_cxx.hpp" // ::Error

#include <cstdint>

/// @file
/// @brief `src/deluge`'s typed spelling of `base/notify/outcome.h`: `::Error` in, codes out.

namespace deluge::outcome {

using base::notify::Document;
using base::notify::OutcomeKind;
using base::notify::Payload;
using base::notify::Where;

[[nodiscard]] constexpr int16_t code(::Error e) {
	return static_cast<int16_t>(e);
}

inline void raise(OutcomeKind kind, Payload payload = {}) {
	base::notify::raise_outcome({kind, payload});
}

[[nodiscard]] constexpr base::notify::DocumentOutcome document(Document what, ::Error e = ::Error::NONE) {
	return {what, code(e)};
}

inline void failed(::Error e, Where where, uint16_t detail = 0) {
	raise(OutcomeKind::Failed, base::notify::FailureOutcome{code(e), where, detail});
}

inline void follow_up(base::notify::FollowUp what, uint32_t id = base::notify::kNoId) {
	raise(OutcomeKind::ViewFollowUp, base::notify::FollowUpOutcome{what, id});
}

} // namespace deluge::outcome

#pragma once

// Freezes the spec run did not expect. A freeze in a host build is caught by a mock and the spec carries on, which can
// hide a real impossible state; every mock reports here, and spec_main fails the run when one happened outside an
// ExpectFreeze scope. Header-only: the mocks live in several archives, and inline variables give the process one
// count however many of them a spec executable links.

#include <atomic>
#include <cstddef>
#include <print>

namespace deluge::test {

namespace detail {
inline std::atomic<std::size_t> unexpected_freezes{0};
inline std::atomic<int> expected_freeze_depth{0};
} // namespace detail

/// @brief Count a freeze; one outside an ExpectFreeze scope fails the spec run and is named on stderr.
/// @param code The freeze's message (its E-code), or null.
inline void note_freeze(const char* code) noexcept {
	if (detail::expected_freeze_depth.load() > 0) {
		return;
	}
	detail::unexpected_freezes.fetch_add(1);
	std::println(stderr, "unexpected freeze: {}", code != nullptr ? code : "(null)");
}

/// @brief How many freezes happened outside an ExpectFreeze scope.
inline std::size_t unexpected_freezes() noexcept {
	return detail::unexpected_freezes.load();
}

/// @brief While alive, freezes are expected: a spec that checks a freeze code opens one around the call.
class ExpectFreeze {
public:
	ExpectFreeze() noexcept { detail::expected_freeze_depth.fetch_add(1); }
	~ExpectFreeze() { detail::expected_freeze_depth.fetch_sub(1); }
	ExpectFreeze(const ExpectFreeze&) = delete;
	ExpectFreeze& operator=(const ExpectFreeze&) = delete;
};

} // namespace deluge::test

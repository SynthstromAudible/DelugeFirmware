// NDEBUG on, deliberately and before every include: expects() must survive the define every shipped build sets. If
// it were ever re-spelled in terms of assert(), the trap example below would stop trapping and this spec would fail.
#ifndef NDEBUG
#define NDEBUG 1
#endif

#include <signal.h>
#include <stdlib.h>

#include "support/spec_main.h"
#include <cppspec.hpp>

#if defined(__unix__) || defined(__APPLE__)
#define DELUGE_SPEC_CAN_FORK 1
#include <sys/wait.h>
#include <unistd.h>
#endif

import std.compat;

import deluge.base.contract;

namespace {

/// Runs \p body in a forked child and reports whether the child died on a signal (SIGILL / SIGTRAP
/// from __builtin_trap, depending on the architecture) rather than returning.
///
/// A child process, not a signal handler with siglongjmp: __builtin_trap is not required to be
/// resumable, the faulting instruction may be re-executed on return from the handler, and the
/// optimiser is entitled to treat everything after a trap as unreachable. Letting a throwaway
/// process die is the only way to observe the trap without the observation changing it.
#ifdef DELUGE_SPEC_CAN_FORK
template <typename F>
bool dies_on_signal(F&& body) {
	const pid_t pid = fork();
	if (pid == 0) {
		body();
		_exit(0); // reached only if the contract did NOT trap
	}
	int status = 0;
	waitpid(pid, &status, 0);
	return WIFSIGNALED(status);
}
#endif

constexpr int32_t checked_seven() {
	deluge::base::expects(1 + 1 == 2);
	return 7;
}

} // namespace

// clang-format off
describe contract("deluge::base::expects", ${
	it("returns when the condition holds, under NDEBUG", _ {
		int evaluations = 0;
		deluge::base::expects((++evaluations, true));
		expect(evaluations).to_equal(1);
	});

#ifdef DELUGE_SPEC_CAN_FORK
	it("traps when the condition fails, under NDEBUG", _ {
		expect(dies_on_signal([] { deluge::base::expects(false); })).to_be_true();
	});
#endif

	it("holds in a constant expression", _ {
		constexpr int32_t value = checked_seven();
		expect(value).to_equal(7);
	});
});
// clang-format on

DELUGE_SPEC(base_expects_spec, contract)

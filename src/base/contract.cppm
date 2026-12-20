/// @file
/// @brief Contracts: preconditions, postconditions and checks that stay in every build. A failed one writes a
///        `contract` frame naming its call site, and the device halts (`deluge_base_contract.h`). There is no resume.
///
/// Each check is an inlined test whose cold branch names its site (the device writes the site's record from the call
/// site, so the decoder knows the file and line) and calls one `noinline` violation function per format.
///
/// @warning Never for a condition a caller can legitimately produce at runtime (clipping, an out-of-range value from
///          the model, a full queue, a corrupt file): those are return values.

module;
#include "deluge_base_contract.h"
#include "deluge_base_events.h"

export module deluge.base.contract;
import std;
export import deluge.base.site;

export namespace deluge::contract {

using site::literals::operator""_f;

/// @brief Whether `audit` checks run (`DELUGE_CONTRACT_AUDIT`): host and test builds and Debug images; not
///        RelWithDebInfo or Release.
inline constexpr bool kAudit = DELUGE_CONTRACT_AUDIT != 0;

namespace detail {

/// @brief A site's id: the device's record offset, or the host's record address. Always inlined into the checking
///        code, whose address the device record keeps.
template <site::fixed_string F, class... A>
[[gnu::always_inline]] inline std::uintptr_t site_of() {
	return site::site_id<"contract", F, site::Kind::Contract, site::Level::Error, std::remove_cvref_t<A>...>();
}

/// @brief The cold half of every check with format @p F: encodes the site and the arguments and enters the violation
///        path. Not inlined, so its return address is in the checking function.
template <site::fixed_string F, class... A>
[[gnu::noinline, gnu::cold, noreturn]] void violated(std::uintptr_t id, const A&... args) {
	constexpr const auto& kParsed = site::parsed_v<F>;
	static_assert(kParsed.error.empty(), kParsed.error);
	static_assert(kParsed.count == sizeof...(A), "the format's placeholders and the arguments differ in number");
	constexpr std::size_t kArgBytes = (site::max_encoded_size<A>() + ... + 0);
	site::Body<10 + kArgBytes> body;
	body.put_leb(id);
	(body.put(args), ...);
	const auto bytes = body.view();
	deluge_contract_violated(bytes.data(), bytes.size(), static_cast<std::uint32_t>(id),
	                         static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(__builtin_return_address(0))),
	                         static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(__builtin_stack_address())));
}

} // namespace detail

/// @brief A precondition: fails with no message; the site names the file and line. A failure in a constant
///        expression is a compile error.
[[gnu::always_inline]] constexpr void expects(bool condition) {
	if (!condition) [[unlikely]] {
		detail::violated<"precondition">(detail::site_of<"precondition">());
	}
}

/// @brief A postcondition: as expects.
[[gnu::always_inline]] constexpr void ensures(bool condition) {
	if (!condition) [[unlikely]] {
		detail::violated<"postcondition">(detail::site_of<"postcondition">());
	}
}

/// @brief A check with a message: `check(voice != nullptr, "E380 voice {} gone"_f, id)`. The message's first word is
///        its E-code when it has one.
template <site::fixed_string F, class... A>
[[gnu::always_inline]] constexpr void check(bool condition, site::fmt<F> /*format*/, const A&... args) {
	if (!condition) [[unlikely]] {
		detail::violated<F>(detail::site_of<F, A...>(), args...);
	}
}

/// @brief A state that must not be reached: `fail("unknown chain kind {}"_f, kind)`.
template <site::fixed_string F, class... A>
[[gnu::always_inline, noreturn]] inline void fail(site::fmt<F> /*format*/, const A&... args) {
	detail::violated<F>(detail::site_of<F, A...>(), args...);
}

/// @brief A check too costly for device images: compiled only where kAudit, and nothing (not even its arguments)
///        where not.
template <site::fixed_string F, class... A>
[[gnu::always_inline]] constexpr void audit(bool condition, site::fmt<F> format, const A&... args) {
	if constexpr (kAudit) {
		check(condition, format, args...);
	}
}

/// @brief audit with no message.
[[gnu::always_inline]] constexpr void audit(bool condition) {
	if constexpr (kAudit) {
		if (!condition) [[unlikely]] {
			detail::violated<"audit">(detail::site_of<"audit">());
		}
	}
}

/// @brief Install the halt's hook (the app's). One slot; a later call replaces it.
inline void set_hook(DelugeContractHook hook) noexcept {
	deluge_contract_set_hook(hook);
}

/// @brief The most PCs a backtrace frame carries.
inline constexpr std::size_t kBacktraceMax = DELUGE_EVENTS_BACKTRACE_MAX;

/// @brief Encode a backtrace frame's body: its site id, then `[flags][count][pc u32 LE × count]`.
/// @param out Where the body goes; at least 3 + 4 × min(pcs.size(), kBacktraceMax) bytes, or nothing is written.
/// @param pcs The PCs, innermost first. Past kBacktraceMax the outer ones are left out and the frame says truncated.
/// @param scanned Whether a stack scan found them, rather than an unwind.
/// @return The body's length; 0 when @p out is too small.
std::size_t encode_backtrace(std::span<std::uint8_t> out, std::span<const std::uint32_t> pcs, bool scanned) noexcept;

/// @brief Unwind the calling thread's stack through the image's unwind tables.
/// @param pcs Filled with return addresses, innermost first, starting in the caller.
/// @return How many it holds: the stack's frames, or pcs.size() when the stack is deeper.
std::size_t capture_backtrace(std::span<std::uintptr_t> pcs) noexcept;

#if DELUGE_CONTRACT_HOST
/// @brief A violation inside an ExpectViolation scope: the site and the rendered message.
struct Violation {
	std::uintptr_t site;
	std::string text;
};

/// @brief While alive, a violation on this thread throws Violation instead of aborting. A violation inside a
///        `noexcept` function still terminates: the throw cannot leave it.
class ExpectViolation {
public:
	ExpectViolation() noexcept;
	~ExpectViolation();
	ExpectViolation(const ExpectViolation&) = delete;
	ExpectViolation& operator=(const ExpectViolation&) = delete;
};
#endif

} // namespace deluge::contract

export namespace deluge::base {

/// @brief Traps unless @p condition holds. The leaf libraries' precondition until they move to contract::expects.
[[gnu::always_inline]] constexpr void expects(bool condition) {
	if (!condition) {
		__builtin_trap();
	}
}

} // namespace deluge::base

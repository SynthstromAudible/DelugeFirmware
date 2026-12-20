/// @file
/// @brief The host builds' violation path: render the violated site's message, then throw it to the spec inside an
///        ExpectViolation scope, or print it and the call chain and abort.

module;
#include "deluge_base_contract.h"
#include "deluge_base_events.h"

module deluge.base.contract;
import std;

namespace deluge::contract {
namespace {

/// The calling thread's open ExpectViolation scopes.
int& expected_depth() {
	thread_local int depth = 0;
	return depth;
}

/// The site id at the front of a frame body (the host's: the record's address, at full width), and the bytes after it.
std::pair<std::uintptr_t, std::span<const std::uint8_t>> split_site(std::span<const std::uint8_t> body) {
	std::uintptr_t id = 0;
	std::size_t i = 0;
	for (unsigned shift = 0; i < body.size(); shift += 7) {
		const std::uint8_t byte = body[i++];
		id |= static_cast<std::uintptr_t>(byte & 0x7fU) << shift;
		if ((byte & 0x80U) == 0) {
			break;
		}
	}
	return {id, body.subspan(i)};
}

/// @p site's message with @p args, or its format text where the tree links no renderer.
std::string render(const DelugeEventsSite* site, std::span<const std::uint8_t> args) {
#if DELUGE_CONTRACT_RENDERER
	std::string out(256, '\0');
	std::size_t n = deluge_events_render_text(site, args.data(), args.size(), out.data(), out.size());
	if (n >= out.size()) {
		out.resize(n + 1);
		n = deluge_events_render_text(site, args.data(), args.size(), out.data(), out.size());
	}
	out.resize(n);
	return out;
#else
	static_cast<void>(args);
	return std::string{site->format, site->format_len};
#endif
}

[[noreturn]] void halt(std::string_view text) {
	std::println(std::cerr, "contract violated: {}", text);
	deluge_contract_emit_backtrace();
	std::abort();
}

} // namespace

ExpectViolation::ExpectViolation() noexcept {
	++expected_depth();
}

ExpectViolation::~ExpectViolation() {
	--expected_depth();
}

} // namespace deluge::contract

extern "C" void deluge_contract_set_hook(DelugeContractHook /*hook*/) {
}

// Where the standard library has std::stacktrace, the trace is symbolized here; elsewhere it is the walk's PCs.
extern "C" void deluge_contract_emit_backtrace() {
#if DELUGE_CONTRACT_STACKTRACE
	// Skips this function's own entry.
	std::println(std::cerr, "{}", std::stacktrace::current(1));
#else
	std::array<std::uintptr_t, deluge::contract::kBacktraceMax> pcs{};
	const std::size_t n = deluge::contract::capture_backtrace(pcs);
	for (std::size_t i = 0; i < n; ++i) {
		std::println(std::cerr, "  #{} {:#x}", i, pcs[i]);
	}
#endif
}

extern "C" void deluge_contract_emit_scan(const std::uint32_t* pcs, std::size_t count) {
	std::println(std::cerr, "probable frames (a stack scan):");
	for (std::size_t i = 0; i < count; ++i) {
		std::println(std::cerr, "  #{} {:#x}", i, pcs[i]);
	}
}

// The site argument is the id cut to 32 bits; a 64-bit host's record address is read whole from the body instead.
// The lr and sp arguments are cut to 32 bits; the host's trace comes from its own unwind instead.
extern "C" [[noreturn]] void deluge_contract_violated(const std::uint8_t* body, std::size_t len, std::uint32_t /*site*/,
                                                      std::uint32_t /*lr*/, std::uint32_t /*sp*/) {
	const auto [id, args] = deluge::contract::split_site({body, len});
	std::string text = deluge::contract::render(reinterpret_cast<const DelugeEventsSite*>(id), args);
	if (deluge::contract::expected_depth() > 0) {
		throw deluge::contract::Violation{.site = id, .text = std::move(text)};
	}
	deluge::contract::halt(text);
}

extern "C" [[noreturn]] void deluge_contract_halt(const DelugeContractHalt* halt) {
	deluge::contract::halt(std::format("site {:#x}", halt->site));
}

/// @file
/// @brief The runtime precondition check for code that may depend on nothing but the standard library.

export module deluge.base.contract;

export namespace deluge::base {

/// @brief Traps unless @p condition holds; survives `-DNDEBUG`.
///
/// Every shipped build defines `NDEBUG`, which compiles `assert()` out; the conditions this guards are memory-safety
/// preconditions (a canvas over too short a span, a pad grid indexed past its storage), where compiling the check out
/// is exactly backwards. A leaf library cannot reach the app's `FREEZE_WITH_ERROR` (that would invert the layering),
/// so it can only stop: `__builtin_trap()` is `udf` on the target and `ud2` on the host, a halt at the violating
/// frame's PC. In a constant expression a failed check is a compile error.
///
/// @warning Never for a condition a caller can legitimately produce at runtime (clipping, an out-of-range value from
///          the model, a full queue): those are return values.
/// @param condition Must hold.
[[gnu::always_inline]] constexpr void expects(bool condition) {
	if (!condition) {
		__builtin_trap();
	}
}

} // namespace deluge::base

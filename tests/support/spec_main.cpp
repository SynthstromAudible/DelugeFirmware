
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <span>

#include "support/spec_main.h"

namespace deluge_spec {
namespace {

/// @brief How many examples (`it` blocks) @p node and everything under it hold.
/// @param node A `describe`, a `context` or an `it`.
/// @return The `it` count; an empty `describe` holds none.
std::size_t count_examples(const CppSpec::Runnable& node) {
	if (dynamic_cast<const CppSpec::ItBase*>(&node) != nullptr) {
		return 1;
	}
	std::size_t count = 0;
	for (const auto& child : node.get_children()) {
		count += count_examples(*child);
	}
	return count;
}

} // namespace

int run_specs(int argc, char** argv, std::span<CppSpec::Description* const> specs) {
	const bool passed = CppSpec::run(argc, argv, specs).is_success();
	std::size_t examples = 0;
	for (const CppSpec::Description* spec : specs) {
		examples += count_examples(*spec);
	}
	std::cout << "SPEC-EXAMPLES " << examples << std::endl;
	return passed && examples > 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

} // namespace deluge_spec

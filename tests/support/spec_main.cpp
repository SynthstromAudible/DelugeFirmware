
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <span>

#include "support/freeze_count.h"
#include "support/spec_main.h"

/// @brief The log sink's count of errors no capture took (deluge.base.log's host sink); null when a spec executable
///        does not link the log library.
extern "C" [[gnu::weak]] std::size_t deluge_log_unexpected_errors() noexcept;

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
	const std::size_t unexpected = deluge_log_unexpected_errors != nullptr ? deluge_log_unexpected_errors() : 0;
	if (unexpected != 0) {
		std::cout << "LOG-UNEXPECTED-ERRORS " << unexpected << std::endl;
	}
	const std::size_t freezes = deluge::test::unexpected_freezes();
	if (freezes != 0) {
		std::cout << "UNEXPECTED-FREEZES " << freezes << " (see stderr)" << std::endl;
	}
	return passed && examples > 0 && unexpected == 0 && freezes == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

} // namespace deluge_spec

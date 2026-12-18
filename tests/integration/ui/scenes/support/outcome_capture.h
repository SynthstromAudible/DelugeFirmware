#pragma once

#include "base/notify/outcome.h"
#include "gui/ui/shell_runtime.h"

#include <algorithm>
#include <vector>

namespace uitest {

/// @brief Records every outcome raised while it lives (`set_outcome_observer`), in raise order.
class OutcomeCapture {
public:
	OutcomeCapture() {
		current() = this;
		deluge::base::notify::set_outcome_observer(&record);
	}
	~OutcomeCapture() {
		deluge::base::notify::set_outcome_observer(nullptr);
		current() = nullptr;
	}
	OutcomeCapture(const OutcomeCapture&) = delete;
	OutcomeCapture& operator=(const OutcomeCapture&) = delete;

	const std::vector<deluge::base::notify::Outcome>& seen() const { return seen_; }
	std::vector<deluge::base::notify::OutcomeKind> kinds() const {
		std::vector<deluge::base::notify::OutcomeKind> out;
		for (const auto& o : seen_) {
			out.push_back(o.kind);
		}
		return out;
	}
	size_t count(deluge::base::notify::OutcomeKind k) const {
		return size_t(std::ranges::count_if(seen_, [k](const auto& o) { return o.kind == k; }));
	}

private:
	static OutcomeCapture*& current() {
		static OutcomeCapture* capture = nullptr;
		return capture;
	}
	static void record(const deluge::base::notify::Outcome& o) { current()->seen_.push_back(o); }
	std::vector<deluge::base::notify::Outcome> seen_;
};

/// @brief Hand the queued outcomes to the shell's presenters now, so the notices they raise reach a `PopupCapture`
///        before the spec reads it.
inline void present_outcomes() {
	deluge::gui::ui::shellRuntime().shell().drain_outcomes();
}

} // namespace uitest

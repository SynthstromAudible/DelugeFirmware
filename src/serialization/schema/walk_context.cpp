#include "serialization/schema/walk_context.h"

namespace deluge::serialization::schema {

std::string WalkContext::path() const {
	std::string joined;
	for (const Step& step : path_) {
		if (!joined.empty()) {
			joined += '/';
		}
		if (step.index == kKeyStep) {
			joined += step.key;
		}
		else {
			joined += std::to_string(step.index);
		}
	}
	return joined;
}

} // namespace deluge::serialization::schema

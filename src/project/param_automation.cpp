/// @file
/// @brief A param manager's lanes taken from another version of it.

#include "project/param_automation.h"

#include "plugin/types/param.h"

namespace deluge::project {
namespace {

/// @brief Each lane of @p into that @p from holds too takes @p from's.
void take_lanes(std::optional<DocParamSet>& into, const std::optional<DocParamSet>& from) {
	if (!into || !from) {
		return;
	}
	for (auto [at, lane] : std::views::enumerate(into->params)) {
		const deluge::plugin::ParamId id{into->first.value + static_cast<uint32_t>(at)};
		if (const DocAutoParam* other = from->find(id)) {
			lane = *other;
		}
	}
}

} // namespace

DocParamManager with_lanes_of(const DocParamManager& structure, const DocParamManager& lanes) {
	DocParamManager out = structure;
	for (auto [into, from] : std::views::zip(out.engine_params, lanes.engine_params)) {
		take_lanes(into, from);
	}
	take_lanes(out.expression, lanes.expression);
	take_lanes(out.arp, lanes.arp);
	for (DocCableDepth& depth : out.cable_depths) {
		const auto other = std::ranges::find(lanes.cable_depths, depth.depth, &DocCableDepth::depth);
		if (other != lanes.cable_depths.end()) {
			depth.amount = other->amount;
		}
	}
	for (DocMidiParam& cc : out.midi_params) {
		const auto other = std::ranges::find(lanes.midi_params, cc.cc, &DocMidiParam::cc);
		if (other != lanes.midi_params.end()) {
			cc.param = other->param;
		}
	}
	return out;
}

} // namespace deluge::project

#include "project/param_codec.h"

#include "arp/element_names.h"
#include "project/automation_codec.h"
#include "project/expression_names.h"
#include "project/midi_command.h"
#include "project/param_edit.h"
#include "serialization/tree.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace deluge::project {
namespace {

using serialization::Value;

/// The expression dimensions a MIDI clip's older `midiParams` names.
constexpr plugin::ParamId kPitchBend{0};
constexpr plugin::ParamId kSlideTimbre{1};
constexpr plugin::ParamId kPressure{2};
constexpr std::size_t kExpressionDimensions = 3;
/// The CC that a community < 1.1 file's mono Y output sent, read as expression Y.
constexpr int32_t kModWheelCc = 1;
/// How far a pre-3.2 pitch bend's nodes are quantised when made to interpolate again.
constexpr int32_t kBendQuantization = 22;
constexpr FirmwareVersion kModWheelAsCcSince = FirmwareVersion::community({.major = 1, .minor = 1, .patch = 0});

/// The lane @p value's text holds, up to @p up_to.
DocAutoParam lane_of(const Value& value, int32_t up_to) {
	const std::string* text = serialization::text_of(&value);
	return text != nullptr ? decode_automation(*text, up_to) : DocAutoParam{};
}

/// The lane of engine param @p id in @p store, or nullptr when no block holds it.
DocAutoParam* engine_lane(DocParamManager& store, plugin::ParamId id) {
	for (std::optional<DocParamSet>& block : store.engine_params) {
		if (block) {
			if (DocAutoParam* lane = block->find(id)) {
				return lane;
			}
		}
	}
	return nullptr;
}

/// @p store's expression lanes, made at their start (0) when it has none.
DocParamSet& expression_of(DocParamManager& store) {
	if (!store.expression) {
		store.expression =
		    DocParamSet{.first = plugin::ParamId{0}, .params = std::vector<DocAutoParam>(kExpressionDimensions)};
	}
	return *store.expression;
}

/// Whether @p a and @p b are the same word, ignoring case (the firmware's `strcasecmp`).
bool same_word(std::string_view a, std::string_view b) {
	return std::ranges::equal(a, b, [](char x, char y) {
		return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
	});
}

} // namespace

DocParamManager new_store(const ParamRead& read) {
	DocParamManager store;
	if (read.naming != nullptr) {
		store.plugin = read.naming->plugin;
		for (std::size_t b = 0; b < read.naming->blocks.size() && b < store.engine_params.size(); ++b) {
			const plugin::ParamBlock& block = read.naming->blocks[b];
			DocParamSet set{.first = block.first, .params = std::vector<DocAutoParam>(block.count)};
			for (std::size_t i = 0; i < block.count; ++i) {
				const plugin::ParamId id{block.first.value + static_cast<uint32_t>(i)};
				if (const plugin::ParamInfo* row = plugin::find_param(read.naming->params, id)) {
					set_base(set.params[i], row->default_value);
				}
			}
			store.engine_params[b] = std::move(set);
		}
	}
	if (read.arp) {
		DocParamSet arp{.first = plugin::ParamId{0}, .params = std::vector<DocAutoParam>(arp::kParamCount)};
		for (std::size_t i = 0; i < arp::kParamCount; ++i) {
			set_base(arp.params[i], arp::default_value(*read.arp, arp::id_at(i)));
		}
		store.arp = std::move(arp);
	}
	return store;
}

void decode_params(const Value& element, const ParamRead& read, DocParamManager& store) {
	if (!element.isMap()) {
		return;
	}
	const auto engine_names =
	    read.naming != nullptr ? read.naming->elements : std::span<const plugin::ParamElementName>{};
	for (const auto& [key, value] : element.entries()) {
		if (key == "patchCables") {
			if (read.plugins != nullptr && read.plugins->instruments.decode_cable_depths != nullptr) {
				store.cable_depths = read.plugins->instruments.decode_cable_depths(value, read.up_to);
			}
			continue;
		}
		if (plugin::is_element_group(engine_names, key)) {
			if (!value.isMap()) {
				continue;
			}
			for (const auto& [member, leaf] : value.entries()) {
				if (const plugin::ParamElementName* row = plugin::find_element_name(engine_names, key, member)) {
					if (DocAutoParam* lane = engine_lane(store, row->id)) {
						*lane = lane_of(leaf, read.up_to);
					}
				}
			}
			continue;
		}
		if (const plugin::ParamElementName* row = plugin::find_element_name(engine_names, {}, key)) {
			if (DocAutoParam* lane = engine_lane(store, row->id)) {
				*lane = lane_of(value, read.up_to);
			}
			continue;
		}
		if (store.arp) {
			if (const plugin::ParamElementName* row = plugin::find_element_name(arp::kElementNames, {}, key)) {
				if (DocAutoParam* lane = store.arp->find(row->id)) {
					*lane = lane_of(value, read.up_to);
				}
			}
		}
	}
}

void decode_expression(const Value& element, int32_t up_to, bool flat_too, DocParamManager& store) {
	if (!element.isMap()) {
		return;
	}
	const auto read_names = [&](const Value& holder) {
		for (const auto& [key, value] : holder.entries()) {
			if (const plugin::ParamElementName* row = plugin::find_element_name(kExpressionElementNames, {}, key)) {
				*expression_of(store).find(row->id) = lane_of(value, up_to);
			}
		}
	};
	if (flat_too) {
		read_names(element);
	}
	if (const Value* data = element.find("expressionData"); data != nullptr && data->isMap()) {
		read_names(*data);
	}
}

void decode_midi_params(const Value& midiParams, const FirmwareVersion& firmware, int32_t loop_length,
                        DocParamManager& store) {
	for (const Value* param : serialization::elements_named(midiParams, "param")) {
		if (!param->isMap()) {
			continue;
		}
		// What the `cc` read so far names: a CC lane, or an expression dimension.
		std::optional<uint8_t> cc;
		std::optional<plugin::ParamId> dimension;
		for (const auto& [key, value] : param->entries()) {
			if (key == "cc") {
				cc.reset();
				dimension.reset();
				const std::string* word = serialization::text_of(&value);
				if (word == nullptr || same_word(*word, "none")) {
					continue;
				}
				if (same_word(*word, "bend")) {
					dimension = kPitchBend;
				}
				else if (same_word(*word, "aftertouch")) {
					dimension = kPressure;
				}
				else if (const std::optional<int64_t> number = serialization::int_of(&value);
				         number && *number >= 0 && *number < kNumRealCcNumbers) {
					if (*number == kModWheelCc && firmware < kModWheelAsCcSince) {
						dimension = kSlideTimbre;
					}
					else {
						cc = static_cast<uint8_t>(*number);
					}
				}
				continue;
			}
			if (key != "value") {
				continue;
			}
			if (dimension) {
				DocAutoParam& lane = *expression_of(store).find(*dimension);
				lane = lane_of(value, loop_length);
				if (*dimension == kPressure) {
					transposeCCValuesToChannelPressure(lane);
				}
				else if (*dimension == kPitchBend) {
					(void)makeInterpolationGoodAgain(lane, loop_length, kBendQuantization);
				}
			}
			else if (cc) {
				// The lanes are held in rising CC order, as the firmware's are.
				auto at = std::ranges::lower_bound(store.midi_params, *cc, {}, &DocMidiParam::cc);
				if (at == store.midi_params.end() || at->cc != *cc) {
					at = store.midi_params.insert(at, DocMidiParam{.cc = *cc});
				}
				at->param = lane_of(value, loop_length);
			}
		}
	}
}

} // namespace deluge::project

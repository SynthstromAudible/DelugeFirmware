#include "project/param_codec.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "plugin/types/param_naming.h"
#include "plugin/types/plugin_id.h"
#include "project/automation_codec.h"
#include "project/baseline_names.h"
#include "project/baselines.h"
#include "project/expression_names.h"
#include "project/midi_command.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "serialization/tree.h"

import std.compat;
import deluge.base.text.ascii;
import deluge.serialization.version;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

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
constexpr serialization::version::FirmwareVersion kModWheelAsCcSince =
    serialization::version::FirmwareVersion::community({.major = 1, .minor = 1, .patch = 0});
/// The flat names an older clip gives its expression dimensions (no flat `pressure` was written).
constexpr std::array<std::string_view, 3> kFlatExpressionNames{"pitchBend", "yExpression", "channelPressure"};

/// The group elements #5425 saves its layered strings in, each naming its params by their file names.
constexpr std::string_view kLayeredPatchedTag = "layeredPatchedParams";
constexpr std::string_view kLayeredUnpatchedTag = "layeredUnpatchedParams";
/// The suffix #5425 gives a dimension's or a CC's name when it saves a layered string there.
constexpr std::string_view kLayeredSuffix = "Layered";

/// Make @p read, whose nodes are offsets from its clip value, the kind @p lane is (tempo's nodes are absolute), and
/// put it in @p lane.
void take_relative(DocAutoParam read, DocAutoParam& lane) {
	const bool absolute = lane.absolute_nodes;
	read.absolute_nodes = false;
	set_absolute_nodes(read, kUnownedBaseline, absolute);
	lane = std::move(read);
}

/// Read @p value into @p lane: a value as the firmware has always saved it, #5425's layered string, or our JSON's
/// layered lane (a map). An empty value, or a layered string or lane it cannot read, leaves it; the lane keeps its
/// kind (tempo's nodes are absolute).
std::expected<void, AutomationError> read_lane(const Value& value, int32_t up_to, DocAutoParam& lane) {
	if (value.is_map()) {
		auto layered = decode_layered_lane(value, up_to);
		if (!layered) {
			return layered.error() == AutomationError::OutOfMemory ? std::unexpected(AutomationError::OutOfMemory)
			                                                       : std::expected<void, AutomationError>{};
		}
		take_relative(*std::move(layered), lane);
		return {};
	}
	if (const std::string* text = serialization::text_of(&value); text != nullptr && is_layered_string(*text)) {
		auto layered = decode_layered_string(*text, up_to);
		if (!layered) {
			return layered.error() == LayeredStringError::OutOfMemory ? std::unexpected(AutomationError::OutOfMemory)
			                                                          : std::expected<void, AutomationError>{};
		}
		DocAutoParam read;
		read.clip_offset = add_saturating(layered->clip_value, -int64_t{kUnownedBaseline});
		read.write_nodes() = std::move(layered->nodes);
		take_relative(std::move(read), lane);
		return {};
	}
	auto read = decode_automation(value, up_to);
	if (read) {
		set_absolute_nodes(*read, 0, lane.absolute_nodes); // the lane's kind stays: tempo's nodes are absolute
		lane = *std::move(read);
		return {};
	}
	if (read.error() == AutomationError::OutOfMemory) {
		return std::unexpected(AutomationError::OutOfMemory);
	}
	return {};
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

/// The CC lane of @p cc in @p store, made at 0 in rising CC order (as the firmware holds them) when it has none.
DocAutoParam& cc_lane(DocParamManager& store, uint8_t cc) {
	auto at = std::ranges::lower_bound(store.midi_params, cc, {}, &DocMidiParam::cc);
	if (at == store.midi_params.end() || at->cc != cc) {
		at = store.midi_params.insert(at, DocMidiParam{.cc = cc});
	}
	return at->param;
}

/// The lane #5425's layered group names @p name: among @p read's plugin's params, then the arp's; nullptr for none.
DocAutoParam* layered_lane(DocParamManager& store, const ParamRead& read, std::string_view name) {
	if (read.naming != nullptr) {
		if (const plugin::ParamInfo* info = plugin::find_param(read.naming->params, name)) {
			return engine_lane(store, info->id);
		}
	}
	if (!store.arp) {
		return nullptr;
	}
	const auto row =
	    std::ranges::find(note_devices::arp::params::kParams, name,
		                  [](const note_devices::arp::params::Param& param) { return param.info.file_name; });
	return row != note_devices::arp::params::kParams.end() ? store.arp->find(row->info.id) : nullptr;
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
					set.params[i].absolute_nodes = row->flags.has(plugin::ParamFlag::AbsoluteAutomation);
					set_base(set.params[i], kUnownedBaseline, row->default_value);
				}
			}
			store.engine_params[b] = std::move(set);
		}
	}
	if (read.arp) {
		DocParamSet arp{.first = plugin::ParamId{0},
		                .params = std::vector<DocAutoParam>(note_devices::arp::params::kParamCount)};
		for (std::size_t i = 0; i < note_devices::arp::params::kParamCount; ++i) {
			set_base(arp.params[i], kUnownedBaseline,
			         note_devices::arp::params::default_value(*read.arp, note_devices::arp::params::id_at(i)));
		}
		store.arp = std::move(arp);
	}
	return store;
}

std::expected<void, AutomationError> decode_params(const Value& element, const ParamRead& read,
                                                   DocParamManager& store) {
	if (!element.is_map()) {
		return {};
	}
	const auto names = read.naming != nullptr ? read.naming->elements : std::span<const plugin::ParamElementName>{};
	for (const auto& [key, value] : element.entries()) {
		if (key == "patchCables") {
			if (read.plugins != nullptr && read.plugins->instruments.decode_cable_depths != nullptr) {
				store.cable_depths = read.plugins->instruments.decode_cable_depths(value, read.up_to);
			}
			if (read.plugins != nullptr && read.plugins->instruments.decode_cable_list != nullptr) {
				store.cables = read.plugins->instruments.decode_cable_list(value, read.up_to);
			}
			continue;
		}
		if (key == kLayeredPatchedTag || key == kLayeredUnpatchedTag) {
			// That group is a sound's alone: the engine passes over a kit's or audio track's
			const bool is_sound = read.naming != nullptr && read.naming->plugin == plugin::kDelugeInstrument;
			if (!value.is_map() || (key == kLayeredPatchedTag && !is_sound)) {
				continue;
			}
			for (const auto& [member, leaf] : value.entries()) {
				if (DocAutoParam* lane = layered_lane(store, read, member)) {
					if (auto done = read_lane(leaf, read.up_to, *lane); !done) {
						return done;
					}
				}
			}
			continue;
		}
		if (plugin::is_element_group(names, key)) {
			if (!value.is_map()) {
				continue;
			}
			for (const auto& [member, leaf] : value.entries()) {
				const plugin::ParamElementName* row = plugin::find_element_name(names, key, member);
				if (DocAutoParam* lane = row != nullptr ? engine_lane(store, row->id) : nullptr) {
					if (auto done = read_lane(leaf, read.up_to, *lane); !done) {
						return done;
					}
				}
			}
			continue;
		}
		DocAutoParam* lane = nullptr;
		if (const plugin::ParamElementName* row = plugin::find_element_name(names, {}, key)) {
			lane = engine_lane(store, row->id);
		}
		else if (store.arp) {
			if (const plugin::ParamElementName* arp_row =
			        plugin::find_element_name(note_devices::arp::params::kElementNames, {}, key)) {
				lane = store.arp->find(arp_row->id);
			}
		}
		if (lane != nullptr) {
			if (auto done = read_lane(value, read.up_to, *lane); !done) {
				return done;
			}
		}
	}
	return {};
}

std::expected<void, AutomationError> decode_expression(const Value& element, int32_t up_to, bool flat_too,
                                                       DocParamManager& store) {
	if (!element.is_map()) {
		return {};
	}
	const auto read_named = [&](std::string_view key, const Value& value) -> std::expected<void, AutomationError> {
		// #5425 names a dimension's layered string by the dimension and a suffix
		if (key.ends_with(kLayeredSuffix)) {
			key.remove_suffix(kLayeredSuffix.size());
		}
		const plugin::ParamElementName* row = plugin::find_element_name(kExpressionElementNames, {}, key);
		return row != nullptr ? read_lane(value, up_to, *expression_of(store).find(row->id))
		                      : std::expected<void, AutomationError>{};
	};
	for (const auto& [key, value] : element.entries()) {
		if (key == "expressionData") {
			if (value.is_map()) {
				for (const auto& [name, leaf] : value.entries()) {
					if (auto done = read_named(name, leaf); !done) {
						return done;
					}
				}
			}
		}
		else if (flat_too && std::ranges::contains(kFlatExpressionNames, key)) {
			if (auto done = read_named(key, value); !done) {
				return done;
			}
		}
	}
	return {};
}

// One branch per `cc` form (none, bend, aftertouch, a number by firmware) and per target the value lands on:
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
std::expected<void, AutomationError> decode_midi_params(const Value& midiParams,
                                                        const serialization::version::FirmwareVersion& firmware,
                                                        int32_t up_to, int32_t loop_length, DocParamManager& store) {
	for (const Value* param : serialization::elements_named(midiParams, "param")) {
		if (!param->is_map()) {
			continue;
		}
		// Where the next `value` goes, as the `cc`s read so far name it.
		std::variant<std::monostate, plugin::ParamId, uint8_t> target;
		for (const auto& [key, value] : param->entries()) {
			if (key == "cc") {
				const std::string* word = serialization::text_of(&value);
				if (word == nullptr || base::text::caseless_equal(*word, "none")) {
					continue;
				}
				if (base::text::caseless_equal(*word, "bend")) {
					target = kPitchBend;
				}
				else if (base::text::caseless_equal(*word, "aftertouch")) {
					target = kPressure;
				}
				else if (const auto number = serialization::int_of(&value);
				         number && *number >= 0 && *number < kNumRealCcNumbers) {
					if (*number == kModWheelCc && firmware < kModWheelAsCcSince) {
						target = kSlideTimbre;
					}
					else {
						const auto cc = static_cast<uint8_t>(*number);
						(void)cc_lane(store, cc);
						target = cc;
					}
				}
				continue;
			}
			// #5425 saves a layered string as `valueLayered`, which needs no pre-3.2 conversion
			const bool layered = key == "valueLayered";
			if (key != "value" && !layered) {
				continue;
			}
			if (const auto* dimension = std::get_if<plugin::ParamId>(&target)) {
				DocAutoParam& lane = *expression_of(store).find(*dimension);
				if (auto done = read_lane(value, up_to, lane); !done) {
					return done;
				}
				if (layered) {
					continue;
				}
				if (*dimension == kPressure) {
					transposeCCValuesToChannelPressure(LaneFrame{}, lane);
				}
				else if (*dimension == kPitchBend) {
					(void)makeInterpolationGoodAgain(LaneFrame{}, lane, loop_length, kBendQuantization);
				}
			}
			else if (const auto* cc = std::get_if<uint8_t>(&target)) {
				if (auto done = read_lane(value, up_to, cc_lane(store, *cc)); !done) {
					return done;
				}
			}
		}
	}
	return {};
}

namespace {

/// A scalar's whole decimal int32: nullopt for any other text.
std::optional<int32_t> whole_int(const Value& value) {
	const std::string* text = serialization::text_of(&value);
	if (text == nullptr) {
		return std::nullopt;
	}
	int32_t number = 0;
	const char* const end = text->data() + text->size();
	const auto [stop, error] = std::from_chars(text->data(), end, number, 10);
	if (error != std::errc{} || stop != end) {
		return std::nullopt;
	}
	return number;
}

/// The route @p read's instrument names @p key by, or nullopt.
std::optional<plugin::ParamId> route_named(const BaselineTagNames& names, std::string_view key) {
	return names.route_of_key != nullptr ? names.route_of_key(key) : std::nullopt;
}

/// A polarity table's entry @p name = @p value, read into @p table, its route recorded in @p named.
void read_polarity(const BaselineTagNames& names, std::string_view name, const Value& value, DocBaselines& table,
                   NamedBaselines& named) {
	if (const auto route = route_named(names, name)) {
		const std::string* word = serialization::text_of(&value);
		table.routes[*route].polarity = polarity_of_word(word != nullptr ? *word : std::string_view{});
		named.polarities.push_back(*route);
	}
}

} // namespace

void read_baseline_tag(std::string_view tag, const Value& map, const BaselineTagNames& names, DocBaselines& table,
                       NamedBaselines& named) {
	named.routes = named.routes || tag == kRouteAmountsTag;
	named.ccs = named.ccs || tag == kCcValuesTag;
	for (const auto& [name, value] : map.entries()) {
		if (tag == kRoutePolaritiesTag) {
			read_polarity(names, name, value, table, named);
			continue;
		}
		const std::optional<int32_t> number = whole_int(value);
		if (!number) {
			continue;
		}
		if (tag == kRouteAmountsTag) {
			if (const auto route = route_named(names, name)) {
				table.routes[*route].amount = *number;
			}
		}
		else if (tag == kCcValuesTag) {
			if (const std::optional<uint8_t> cc = cc_of_key(name)) {
				table.ccs[*cc] = *number;
			}
		}
		else if (names.naming != nullptr) {
			if (const plugin::ParamInfo* info = plugin::find_param(names.naming->params, name)) {
				table.params[info->id] = *number;
			}
		}
	}
}

DecodedBaselines decode_baselines(const Value& element, BaselineHolder holder, const plugin::ParamNaming* naming,
                                  std::optional<plugin::ParamId> (*route_of_key)(std::string_view)) {
	DecodedBaselines decoded;
	if (!element.is_map()) {
		return decoded;
	}
	const BaselineTagNames names{.naming = naming, .route_of_key = route_of_key};
	for (const auto& [tag, map] : element.entries()) {
		if (!is_baseline_tag(tag, holder)) {
			continue;
		}
		decoded.any_table = true;
		if (map.is_map()) {
			read_baseline_tag(tag, map, names, decoded.table, decoded.named);
		}
	}
	return decoded;
}

bool fix_pre_v2_cc_lanes(std::vector<DocMidiParam>& ccs, int32_t clip_length) {
	constexpr uint8_t kFirstExpressionKey = 120;
	for (DocMidiParam& entry : ccs) {
		if (entry.cc >= kFirstExpressionKey) {
			return true;
		}
		if (!makeInterpolationGoodAgain(kUnownedFrame, entry.param, clip_length, 25)) {
			return false;
		}
	}
	return true;
}

} // namespace deluge::project

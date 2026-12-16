#include "project/schema/param_schema.h"

#include "arp/element_names.h"
#include "arp/params.h"
#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"
#include "plugin/types/plugin_id.h"
#include "project/backed_params.h"
#include "project/baseline_names.h"
#include "project/baselines.h"
#include "project/clip_params.h"
#include "project/edit_guard.h"
#include "project/expression_names.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_layers.h"
#include "project/schema/clip_schema.h"
#include "project/schema/output_schema.h"
#include "serialization/schema/plugin_node.h"
#include "serialization/schema/report.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace deluge::project::schema {

namespace {

using serialization::ScalarKind;
using serialization::Value;
using serialization::schema::Extras;
using serialization::schema::LoadNote;

constexpr std::string_view kPluginKey = "plugin";
constexpr std::string_view kLanesKey = "lanes";
constexpr std::string_view kCablesKey = "cables";
constexpr std::string_view kCableDepthsKey = "cableDepths";
constexpr std::string_view kExpressionKey = "expression";
constexpr std::string_view kArpKey = "arp";
constexpr std::string_view kMidiKey = "midi";
constexpr std::string_view kClipOffsetKey = "clipOffset";
constexpr std::string_view kNodesKey = "nodes";
constexpr std::string_view kRouteKey = "route";
constexpr std::string_view kPolarityKey = "polarity";
constexpr std::string_view kCcKey = "cc";
constexpr std::string_view kLaneKey = "lane";
constexpr std::string_view kParamsKey = "params";
constexpr std::string_view kRoutesKey = "routes";
constexpr std::string_view kCcsKey = "ccs";
constexpr std::string_view kAmountKey = "amount";
constexpr std::string_view kValueKey = "value";
/// The keys of a set whose kept entries are merged into what the set writes there, not written beside it.
constexpr std::array kMergedKeys{kLanesKey, kCablesKey, kCableDepthsKey, kExpressionKey, kArpKey};
/// How many expression dimensions a set's expression holds (pitch bend, Y, pressure).
constexpr std::size_t kExpressionLanes = 3;

[[nodiscard]] const CleanContext& clean(const sch::WalkContext& context) {
	return *static_cast<const CleanContext*>(context.user());
}

// The names.

[[nodiscard]] const plugin::ParamNaming* naming_named(const CodecPlugins& plugins, std::string_view name) {
	const auto found =
	    std::ranges::find(plugins.namings, name, [](const plugin::ParamNaming& naming) { return naming.plugin.name; });
	return found != plugins.namings.end() ? &*found : nullptr;
}

[[nodiscard]] const plugin::ParamNaming* naming_of(const CodecPlugins& plugins, plugin::PluginId id) {
	return id.name.empty() ? nullptr : plugin::naming_for(plugins.namings, id);
}

/// The naming of the params an owner's baselines hold: a sound's the instrument's, a kit's, an audio track's and the
/// song's the host chain's; none for a MIDI track's (its CCs only).
[[nodiscard]] const plugin::ParamNaming* baseline_naming(const CodecPlugins& plugins, std::string_view element) {
	if (element == "sound") {
		return plugin::naming_for(plugins.namings, plugin::kDelugeInstrument);
	}
	if (element == "kit" || element == "audioTrack" || element == "song") {
		return plugin::naming_for(plugins.namings, plugin::kGlobalEffectable);
	}
	return nullptr;
}

[[nodiscard]] std::string_view param_name(const plugin::ParamNaming& naming, plugin::ParamId id) {
	const plugin::ParamInfo* row = plugin::find_param(naming.params, id);
	return row != nullptr ? row->file_name : std::string_view{};
}

[[nodiscard]] std::optional<plugin::ParamId> param_named(const plugin::ParamNaming& naming, std::string_view name) {
	const auto row = std::ranges::find(naming.params, name, &plugin::ParamInfo::file_name);
	return row != naming.params.end() ? std::optional{row->id} : std::nullopt;
}

[[nodiscard]] std::optional<plugin::ParamId> element_named(std::span<const plugin::ParamElementName> names,
                                                           std::string_view name) {
	const plugin::ParamElementName* row = plugin::find_element_name(names, {}, name);
	return row != nullptr ? std::optional{row->id} : std::nullopt;
}

[[nodiscard]] std::string route_name(const CodecPlugins& plugins, plugin::ParamId depth) {
	return plugins.instruments.route_key != nullptr ? plugins.instruments.route_key(depth) : std::string{};
}

[[nodiscard]] std::optional<plugin::ParamId> route_named(const CodecPlugins& plugins, std::string_view key) {
	return plugins.instruments.route_of_key != nullptr ? plugins.instruments.route_of_key(key) : std::nullopt;
}

// Writing.

/// What a node's stored offset is moved by to be written as its offset from the clip value: an absolute lane (tempo's,
/// which has no baseline) holds its nodes' values. The layered JSON's lanes are written so (encode_layered_lane).
[[nodiscard]] int64_t node_shift(const DocAutoParam& lane) {
	return lane.absolute_nodes ? -lane.clip_offset : 0;
}

[[nodiscard]] Value encode_lane(const DocAutoParam& lane) {
	Value out = Value::makeMap();
	if (lane.clip_offset != 0) {
		out.set(std::string{kClipOffsetKey}, Value::makeNumber(lane.clip_offset));
	}
	if (!lane.nodes().empty()) {
		Value nodes = Value::makeArray();
		for (const RelativeParamNode& node : lane.nodes()) {
			Value item = Value::makeArray();
			item.append(Value::makeNumber(node.pos));
			item.append(Value::makeNumber(node.interpolated() ? 1 : 0));
			item.append(Value::makeNumber(add_saturating(node.offset(), node_shift(lane))));
			nodes.append(std::move(item));
		}
		out.set(std::string{kNodesKey}, std::move(nodes));
	}
	return out;
}

[[nodiscard]] const Value* kept_at(const Extras& extras, std::string_view key) {
	const auto entries = extras.entries();
	const auto found = std::ranges::find(entries, key, &Extras::Entry::first);
	return found != entries.end() ? &found->second : nullptr;
}

/// @p into with what @p extras kept at @p key appended: a map's entries, or a list's items.
void merge_kept(Value& into, const Extras& extras, std::string_view key) {
	const Value* kept = kept_at(extras, key);
	if (kept == nullptr) {
		return;
	}
	if (kept->isMap() && into.isMap()) {
		for (const auto& [name, value] : kept->entries()) {
			into.set(name, value);
		}
	}
	else if (kept->isArray() && into.isArray()) {
		for (const Value& item : kept->items()) {
			into.append(item);
		}
	}
}

/// Each held lane of @p set the @p names name, by name.
template <typename Names>
[[nodiscard]] Value encode_named(const DocParamSet& set, const Names& names) {
	Value out = Value::makeMap();
	for (std::size_t i = 0; i < set.params.size(); ++i) {
		const DocAutoParam& lane = set.params[i];
		const std::string_view name = names(plugin::ParamId{set.first.value + static_cast<uint32_t>(i)});
		if (held(lane) && !name.empty()) {
			out.set(std::string{name}, encode_lane(lane));
		}
	}
	return out;
}

[[nodiscard]] std::string_view element_name(std::span<const plugin::ParamElementName> names, plugin::ParamId id) {
	const auto row = std::ranges::find(names, id, &plugin::ParamElementName::id);
	return row != names.end() ? row->name : std::string_view{};
}

// Reading.

/// Where a read is in the node it was handed, and what it noted on the way. A read that fails leaves `at` where it
/// failed.
struct Cursor {
	std::vector<std::string> at;
	std::vector<std::pair<LoadNote::Kind, std::vector<std::string>>> notes;

	void enter(std::string_view key) { at.emplace_back(key); }
	void enter(std::size_t index) { at.push_back(std::to_string(index)); }
	void leave() { at.pop_back(); }
	void note(LoadNote::Kind kind) { notes.emplace_back(kind, at); }
	void note_at(std::string_view key, LoadNote::Kind kind) {
		enter(key);
		note(kind);
		leave();
	}
};

/// What a number in a document reads as.
enum class Number : uint8_t { Whole, NotWhole, TooLarge };

[[nodiscard]] std::pair<Number, int64_t> number_of(const Value& node) {
	if (!node.isScalar() || node.scalarKind() != ScalarKind::NUMBER) {
		return {Number::NotWhole, 0};
	}
	const std::string& text = node.str();
	int64_t value = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (error == std::errc::result_out_of_range) {
		return {Number::TooLarge, 0};
	}
	if (error != std::errc{} || end != text.data() + text.size()) {
		return {Number::NotWhole, 0};
	}
	if (!loadable(value)) {
		return {Number::TooLarge, 0};
	}
	return {Number::Whole, value};
}

/// A whole number within [@p min, @p max].
[[nodiscard]] std::optional<int64_t> bounded(const Value& node, int64_t min, int64_t max) {
	const auto [kind, value] = number_of(node);
	if (kind != Number::Whole || value < min || value > max) {
		return std::nullopt;
	}
	return value;
}

[[nodiscard]] const std::string* text(const Value& node) {
	return node.isScalar() && node.scalarKind() == ScalarKind::TEXT ? &node.str() : nullptr;
}

[[nodiscard]] std::optional<uint8_t> polarity_named(const Value& node) {
	const std::string* word = text(node);
	if (word == nullptr) {
		return std::nullopt;
	}
	if (*word == polarity_word(0)) {
		return 0;
	}
	if (*word == polarity_word(1)) {
		return 1;
	}
	return std::nullopt;
}

/// What reading a lane did.
enum class LaneRead : uint8_t { Read, Dropped, Bad };

[[nodiscard]] LaneRead read_nodes(const Value& node, DocAutoParam& lane, Cursor& cursor) {
	if (!node.isArray()) {
		return LaneRead::Bad;
	}
	ParamNodeVector nodes;
	std::optional<int32_t> last;
	for (std::size_t i = 0; i < node.items().size(); ++i) {
		cursor.enter(i);
		const Value& item = node.items()[i];
		if (!item.isArray() || item.items().size() != 3) {
			return LaneRead::Bad;
		}
		const auto pos = bounded(item.items()[0], 0, std::numeric_limits<int32_t>::max());
		const auto interpolated = bounded(item.items()[1], 0, 1);
		const auto [kind, offset] = number_of(item.items()[2]);
		if (!pos || !interpolated || kind == Number::NotWhole || (last && *pos <= *last)) {
			return LaneRead::Bad;
		}
		if (kind == Number::TooLarge) {
			cursor.note(LoadNote::Kind::ValueDropped);
			cursor.leave();
			return LaneRead::Dropped;
		}
		last = static_cast<int32_t>(*pos);
		const auto at = nodes.insertSorted(*last, true);
		if (!at) {
			return LaneRead::Bad;
		}
		RelativeParamNode& made = *nodes.tryGet(*at);
		made.set_offset(offset);
		made.set_interpolated(*interpolated != 0);
		cursor.leave();
	}
	lane.write_nodes() = std::move(nodes);
	return LaneRead::Read;
}

/// Read the fields of the lane @p node into @p lane, its nodes' offsets as written.
[[nodiscard]] LaneRead read_lane_fields(const Value& node, DocAutoParam& lane, Cursor& cursor) {
	if (!node.isMap()) {
		return LaneRead::Bad;
	}
	for (const auto& [key, value] : node.entries()) {
		cursor.enter(key);
		LaneRead read = LaneRead::Read;
		if (key == kClipOffsetKey) {
			const auto [kind, offset] = number_of(value);
			if (kind == Number::NotWhole) {
				return LaneRead::Bad;
			}
			if (kind == Number::TooLarge) {
				cursor.note(LoadNote::Kind::ValueDropped);
				read = LaneRead::Dropped;
			}
			lane.clip_offset = offset;
		}
		else if (key == kNodesKey) {
			read = read_nodes(value, lane, cursor);
		}
		else {
			cursor.note(LoadNote::Kind::UnknownKeyDropped);
		}
		if (read == LaneRead::Bad) {
			return read;
		}
		cursor.leave();
		if (read == LaneRead::Dropped) {
			lane.clip_offset = 0;
			lane.clear_nodes();
			return read;
		}
	}
	return LaneRead::Read;
}

/// Read @p node into @p lane; a lane holding a number a load does not accept (loadable) is left unheld, the drop
/// noted. Each node is read as its offset from the clip value, and stored as the lane holds it.
[[nodiscard]] LaneRead read_lane(const Value& node, DocAutoParam& lane, Cursor& cursor) {
	LaneRead read = read_lane_fields(node, lane, cursor);
	if (read == LaneRead::Read && lane.absolute_nodes && !lane.nodes().empty()) {
		for (RelativeParamNode& made : lane.write_nodes()) {
			made.set_offset(add_saturating(made.offset(), lane.clip_offset));
		}
	}
	return read;
}

/// Read each lane of the map @p node into the lane of @p set its name names; a name naming none is kept at @p key in
/// @p extras.
template <typename Named>
[[nodiscard]] bool read_named(const Value& node, const Named& named, DocParamSet& set, std::string_view key,
                              Extras& extras, Cursor& cursor) {
	if (!node.isMap()) {
		return false;
	}
	Value unknown = Value::makeMap();
	for (const auto& [name, value] : node.entries()) {
		const std::optional<plugin::ParamId> id = named(name);
		DocAutoParam* lane = id ? set.find(*id) : nullptr;
		if (lane == nullptr) {
			unknown.set(name, value);
			cursor.note_at(name, LoadNote::Kind::UnknownKeyKept);
			continue;
		}
		cursor.enter(name);
		if (read_lane(value, *lane, cursor) == LaneRead::Bad) {
			return false;
		}
		cursor.leave();
	}
	if (!unknown.entries().empty()) {
		extras.keep(std::string{key}, std::move(unknown));
	}
	return true;
}

/// A set of @p count unheld lanes from @p first, each with its row's node reference.
[[nodiscard]] DocParamSet unheld_set(plugin::ParamId first, std::size_t count,
                                     const plugin::ParamNaming* naming = nullptr) {
	DocParamSet set{.first = first, .params = std::vector<DocAutoParam>(count)};
	if (naming != nullptr) {
		for (std::size_t i = 0; i < count; ++i) {
			const plugin::ParamInfo* row =
			    plugin::find_param(naming->params, plugin::ParamId{first.value + static_cast<uint32_t>(i)});
			set.params[i].absolute_nodes = row != nullptr && row->flags.has(plugin::ParamFlag::AbsoluteAutomation);
		}
	}
	return set;
}

[[nodiscard]] bool read_cables(const Value& node, DocParamManager& set, const CodecPlugins& plugins, Cursor& cursor) {
	if (!node.isArray()) {
		return false;
	}
	Value unknown = Value::makeArray();
	for (std::size_t i = 0; i < node.items().size(); ++i) {
		cursor.enter(i);
		const Value& item = node.items()[i];
		if (!item.isMap() || item.find(kRouteKey) == nullptr || text(*item.find(kRouteKey)) == nullptr) {
			return false;
		}
		const Value* polarity_node = item.find(kPolarityKey);
		const std::optional<uint8_t> polarity =
		    polarity_node != nullptr ? polarity_named(*polarity_node) : std::nullopt;
		if (!polarity) {
			cursor.enter(kPolarityKey);
			return false;
		}
		if (const std::optional<plugin::ParamId> depth = route_named(plugins, *text(*item.find(kRouteKey)))) {
			set.cables.push_back({.depth = *depth, .polarity = *polarity});
		}
		else {
			unknown.append(item);
			cursor.note(LoadNote::Kind::UnknownKeyKept);
		}
		cursor.leave();
	}
	if (!unknown.items().empty()) {
		set.extras.keep(std::string{kCablesKey}, std::move(unknown));
	}
	return true;
}

[[nodiscard]] bool read_cable_depths(const Value& node, DocParamManager& set, const CodecPlugins& plugins,
                                     Cursor& cursor) {
	if (!node.isMap()) {
		return false;
	}
	Value unknown = Value::makeMap();
	for (const auto& [key, value] : node.entries()) {
		const std::optional<plugin::ParamId> depth = route_named(plugins, key);
		if (!depth) {
			unknown.set(key, value);
			cursor.note_at(key, LoadNote::Kind::UnknownKeyKept);
			continue;
		}
		cursor.enter(key);
		DocCableDepth& lane = set.cable_depths.emplace_back(DocCableDepth{.depth = *depth, .amount = {}});
		if (read_lane(value, lane.amount, cursor) == LaneRead::Bad) {
			return false;
		}
		cursor.leave();
	}
	if (!unknown.entries().empty()) {
		set.extras.keep(std::string{kCableDepthsKey}, std::move(unknown));
	}
	return true;
}

[[nodiscard]] bool read_midi(const Value& node, DocParamManager& set, Cursor& cursor) {
	if (!node.isArray()) {
		return false;
	}
	for (std::size_t i = 0; i < node.items().size(); ++i) {
		cursor.enter(i);
		const Value& item = node.items()[i];
		const Value* cc_node = item.isMap() ? item.find(kCcKey) : nullptr;
		const std::optional<int64_t> cc = cc_node != nullptr ? bounded(*cc_node, 0, 127) : std::nullopt;
		if (!cc) {
			return false;
		}
		DocMidiParam& lane = set.midi_params.emplace_back(DocMidiParam{.cc = static_cast<uint8_t>(*cc), .param = {}});
		if (const Value* lane_node = item.find(kLaneKey)) {
			cursor.enter(kLaneKey);
			if (read_lane(*lane_node, lane.param, cursor) == LaneRead::Bad) {
				return false;
			}
			cursor.leave();
		}
		cursor.leave();
	}
	return true;
}

/// Read the engine lanes of the map @p node into @p set, each into the block holding its param; a name @p naming does
/// not give a lane of the set is kept in the set's extras.
[[nodiscard]] bool read_lanes(const Value& node, const plugin::ParamNaming& naming, DocParamManager& set,
                              Cursor& cursor) {
	if (!node.isMap()) {
		return false;
	}
	Value unknown = Value::makeMap();
	for (const auto& [name, value] : node.entries()) {
		const std::optional<plugin::ParamId> id = param_named(naming, name);
		DocAutoParam* lane = id ? set.findEngineParam(*id) : nullptr;
		if (lane == nullptr) {
			unknown.set(name, value);
			cursor.note_at(name, LoadNote::Kind::UnknownKeyKept);
			continue;
		}
		cursor.enter(name);
		if (read_lane(value, *lane, cursor) == LaneRead::Bad) {
			return false;
		}
		cursor.leave();
	}
	if (!unknown.entries().empty()) {
		set.extras.keep(std::string{kLanesKey}, std::move(unknown));
	}
	return true;
}

/// Read the set member at @p key of a set named by @p naming (null: none) into @p set.
[[nodiscard]] bool read_member(std::string_view key, const Value& value, const plugin::ParamNaming* naming,
                               const CodecPlugins& plugins, DocParamManager& set, Cursor& cursor) {
	if (key == kLanesKey) {
		if (naming != nullptr) {
			return read_lanes(value, *naming, set, cursor);
		}
		set.extras.keep(std::string{key}, value); // lanes of a set naming no plugin, which no param of ours is
		cursor.note(LoadNote::Kind::UnknownKeyKept);
		return true;
	}
	if (key == kCablesKey) {
		return read_cables(value, set, plugins, cursor);
	}
	if (key == kCableDepthsKey) {
		return read_cable_depths(value, set, plugins, cursor);
	}
	if (key == kExpressionKey) {
		set.expression = unheld_set(plugin::ParamId{0}, kExpressionLanes);
		return read_named(
		    value, [](std::string_view name) { return element_named(kExpressionWrittenNames, name); }, *set.expression,
		    key, set.extras, cursor);
	}
	if (key == kArpKey) {
		set.arp = unheld_set(plugin::ParamId{0}, arp::kParamCount);
		return read_named(
		    value, [](std::string_view name) { return element_named(arp::kElementNames, name); }, *set.arp, key,
		    set.extras, cursor);
	}
	if (key == kMidiKey) {
		return read_midi(value, set, cursor);
	}
	set.extras.keep(std::string{key}, value);
	cursor.note(LoadNote::Kind::UnknownKeyKept);
	return true;
}

/// What reading a set did.
enum class SetRead : uint8_t { Decoded, Keep, Bad };

[[nodiscard]] SetRead read_set(const Value& node, const CodecPlugins& plugins, DocParamManager& set, Cursor& cursor) {
	if (!node.isMap()) {
		return SetRead::Bad;
	}
	const plugin::ParamNaming* naming = nullptr;
	if (const Value* plugin_node = node.find(kPluginKey)) {
		const std::string* name = text(*plugin_node);
		if (name == nullptr) {
			cursor.enter(kPluginKey);
			return SetRead::Bad;
		}
		naming = naming_named(plugins, *name);
		if (naming == nullptr) {
			return SetRead::Keep; // a plugin this firmware does not have: its node is kept whole
		}
		set.plugin = naming->plugin;
		for (std::size_t b = 0; b < naming->blocks.size() && b < set.engine_params.size(); ++b) {
			set.engine_params[b] = unheld_set(naming->blocks[b].first, naming->blocks[b].count, naming);
		}
	}
	const DefaultWriteScope scope{LaneWrite::Load}; // a file being read: no history holds it
	for (const auto& [key, value] : node.entries()) {
		if (key == kPluginKey) {
			continue;
		}
		cursor.enter(key);
		if (!read_member(key, value, naming, plugins, set, cursor)) {
			return SetRead::Bad;
		}
		cursor.leave();
	}
	return SetRead::Decoded;
}

constexpr int64_t kMinBaseline = std::numeric_limits<int32_t>::min();
constexpr int64_t kMaxBaseline = std::numeric_limits<int32_t>::max();

[[nodiscard]] bool read_baseline_params(const Value& node, const plugin::ParamNaming* naming, DocBaselines& table,
                                        Cursor& cursor) {
	if (!node.isMap()) {
		return false;
	}
	for (const auto& [name, entry] : node.entries()) {
		const std::optional<plugin::ParamId> id = naming != nullptr ? param_named(*naming, name) : std::nullopt;
		if (!id) {
			cursor.note_at(name, LoadNote::Kind::UnknownKeyDropped);
			continue;
		}
		const std::optional<int64_t> baseline = bounded(entry, kMinBaseline, kMaxBaseline);
		if (!baseline) {
			cursor.enter(name);
			return false;
		}
		table.params[*id] = static_cast<int32_t>(*baseline);
	}
	return true;
}

[[nodiscard]] std::optional<RouteBaseline> read_route_baseline(const Value& node, Cursor& cursor) {
	if (!node.isMap()) {
		return std::nullopt;
	}
	RouteBaseline baseline;
	for (const auto& [field, value] : node.entries()) {
		cursor.enter(field);
		if (field == kAmountKey) {
			const std::optional<int64_t> amount = bounded(value, kMinBaseline, kMaxBaseline);
			if (!amount) {
				return std::nullopt;
			}
			baseline.amount = static_cast<int32_t>(*amount);
		}
		else if (field == kPolarityKey) {
			const std::optional<uint8_t> polarity = polarity_named(value);
			if (!polarity) {
				return std::nullopt;
			}
			baseline.polarity = *polarity;
		}
		else {
			cursor.note(LoadNote::Kind::UnknownKeyDropped);
		}
		cursor.leave();
	}
	return baseline;
}

[[nodiscard]] bool read_baseline_routes(const Value& node, const CodecPlugins& plugins, DocBaselines& table,
                                        Cursor& cursor) {
	if (!node.isMap()) {
		return false;
	}
	for (const auto& [route, entry] : node.entries()) {
		const std::optional<plugin::ParamId> depth = route_named(plugins, route);
		if (!depth) {
			cursor.note_at(route, LoadNote::Kind::UnknownKeyDropped);
			continue;
		}
		cursor.enter(route);
		const std::optional<RouteBaseline> baseline = read_route_baseline(entry, cursor);
		if (!baseline) {
			return false;
		}
		table.routes[*depth] = *baseline;
		cursor.leave();
	}
	return true;
}

[[nodiscard]] bool read_baseline_ccs(const Value& node, DocBaselines& table, Cursor& cursor) {
	if (!node.isArray()) {
		return false;
	}
	for (std::size_t i = 0; i < node.items().size(); ++i) {
		cursor.enter(i);
		const Value& item = node.items()[i];
		const Value* cc_node = item.isMap() ? item.find(kCcKey) : nullptr;
		const Value* value_node = item.isMap() ? item.find(kValueKey) : nullptr;
		const std::optional<int64_t> cc = cc_node != nullptr ? bounded(*cc_node, 0, 127) : std::nullopt;
		const std::optional<int64_t> baseline =
		    value_node != nullptr ? bounded(*value_node, kMinBaseline, kMaxBaseline) : std::nullopt;
		if (!cc || !baseline) {
			return false;
		}
		table.ccs[static_cast<uint8_t>(*cc)] = static_cast<int32_t>(*baseline);
		cursor.leave();
	}
	return true;
}

[[nodiscard]] bool read_baselines(const Value& node, const plugin::ParamNaming* naming, const CodecPlugins& plugins,
                                  DocBaselines& table, Cursor& cursor) {
	if (!node.isMap()) {
		return false;
	}
	for (const auto& [key, value] : node.entries()) {
		cursor.enter(key);
		bool read = true;
		if (key == kParamsKey) {
			read = read_baseline_params(value, naming, table, cursor);
		}
		else if (key == kRoutesKey) {
			read = read_baseline_routes(value, plugins, table, cursor);
		}
		else if (key == kCcsKey) {
			read = read_baseline_ccs(value, table, cursor);
		}
		else {
			cursor.note(LoadNote::Kind::UnknownKeyDropped);
		}
		if (!read) {
			return false;
		}
		cursor.leave();
	}
	return true;
}

// The walk.

/// The walk's context at the cursor: each note made there, and on a failure the path it failed at.
void report(const Cursor& cursor, sch::WalkContext& context) {
	for (const auto& [kind, path] : cursor.notes) {
		for (const std::string& key : path) {
			context.enter(key);
		}
		context.note(kind);
		for (std::size_t i = 0; i < path.size(); ++i) {
			context.leave();
		}
	}
}

sch::PluginRead failed(const Cursor& cursor, sch::WalkContext& context) {
	report(cursor, context);
	for (const std::string& key : cursor.at) {
		context.enter(key); // the walk's error names where the read failed
	}
	return sch::PluginRead::BAD;
}

/// Read @p node as a set, and give it to @p place.
template <typename Place>
sch::PluginRead read_set_node(const Value& node, sch::WalkContext& context, const Place& place) {
	if (sch::is_null(node)) {
		return sch::PluginRead::DECODED;
	}
	DocParamManager set;
	Cursor cursor;
	switch (read_set(node, *clean(context).plugins, set, cursor)) {
	case SetRead::Decoded:
		report(cursor, context);
		place(std::move(set));
		return sch::PluginRead::DECODED;
	case SetRead::Keep:
		return sch::PluginRead::KEEP;
	case SetRead::Bad:
		break;
	}
	return failed(cursor, context);
}

/// Read @p node as @p owner's baseline table, named by @p naming, into @p baselines.
sch::PluginRead read_baselines_node(const Value& node, sch::WalkContext& context, const plugin::ParamNaming* naming,
                                    Baselines& baselines, const OwnerId& owner) {
	if (sch::is_null(node)) {
		return sch::PluginRead::DECODED;
	}
	DocBaselines table;
	Cursor cursor;
	if (!read_baselines(node, naming, *clean(context).plugins, table, cursor)) {
		return failed(cursor, context);
	}
	report(cursor, context);
	const EditGuard guard{ModelEdit::PARAM_STORE};
	*baselines.by_owner.write(owner) = std::move(table);
	return sch::PluginRead::DECODED;
}

void write_set(const DocParamManager* set, sch::Writer& out, const sch::WalkContext& context) {
	if (set == nullptr) {
		out.null();
		return;
	}
	out.value(encode_param_set(*set, *clean(context).plugins));
}

void write_table(const DocBaselines* table, const plugin::ParamNaming* naming, sch::Writer& out,
                 const sch::WalkContext& context) {
	if (table == nullptr) {
		out.null();
		return;
	}
	out.value(encode_baseline_table(*table, naming, *clean(context).plugins));
}

void place_backed(BackedParams& sets, const OwnerId& owner, std::optional<uint32_t> clip, DocParamManager set) {
	const EditGuard guard{ModelEdit::PARAM_STORE};
	sets.by_owner[BackedParamKey{.owner = owner, .clip_id = clip}] = std::move(set);
}

[[nodiscard]] const ConstOutputView& output_view(const void* member) {
	return *static_cast<const ConstOutputView*>(member);
}
[[nodiscard]] OwnerId output_owner(const ConstOutputView& view) {
	return OwnerId::instrument(view.entry->id);
}
[[nodiscard]] const ConstDrumView& drum_view(const void* member) {
	return *static_cast<const ConstDrumView*>(member);
}
[[nodiscard]] OwnerId drum_owner(const ConstDrumView& view) {
	return OwnerId::drum(view.entry->id);
}

/// A clip's set: an audio clip's its own, a synth or kit clip's over its track, a MIDI or CV clip's its own.
[[nodiscard]] const DocParamManager* clip_set(const ConstClipView& view) {
	const uint32_t id = view.entry->id;
	if (!view.entry->audio) {
		if (const DocParamManager* backed = view.sets->find(OwnerId::instrument(view.entry->track), id)) {
			return backed;
		}
	}
	const auto own = view.own->by_id.find(id);
	return own != view.own->by_id.end() ? &own->second : nullptr;
}

} // namespace

namespace {

[[nodiscard]] Value encode_lanes(const DocParamManager& set, const plugin::ParamNaming* naming) {
	Value lanes = Value::makeMap();
	if (naming != nullptr) {
		for (const std::optional<DocParamSet>& block : set.engine_params) {
			if (block) {
				Value named = encode_named(*block, [&](plugin::ParamId id) { return param_name(*naming, id); });
				for (const auto& [name, lane] : named.entries()) {
					lanes.set(name, lane);
				}
			}
		}
	}
	merge_kept(lanes, set.extras, kLanesKey);
	return lanes;
}

[[nodiscard]] Value encode_cables(const DocParamManager& set, const CodecPlugins& plugins) {
	Value cables = Value::makeArray();
	for (const DocCable& cable : set.cables) {
		const std::string route = route_name(plugins, cable.depth);
		if (!route.empty()) {
			Value item = Value::makeMap();
			item.set(std::string{kRouteKey}, Value::makeScalar(route));
			item.set(std::string{kPolarityKey}, Value::makeScalar(std::string{polarity_word(cable.polarity)}));
			cables.append(std::move(item));
		}
	}
	merge_kept(cables, set.extras, kCablesKey);
	return cables;
}

[[nodiscard]] Value encode_cable_depths(const DocParamManager& set, const CodecPlugins& plugins) {
	Value depths = Value::makeMap();
	for (const DocCableDepth& lane : set.cable_depths) {
		const std::string route = route_name(plugins, lane.depth);
		if (!route.empty()) {
			depths.set(route, encode_lane(lane.amount));
		}
	}
	merge_kept(depths, set.extras, kCableDepthsKey);
	return depths;
}

[[nodiscard]] Value encode_midi(const DocParamManager& set) {
	Value midi = Value::makeArray();
	for (const DocMidiParam& lane : set.midi_params) {
		Value item = Value::makeMap();
		item.set(std::string{kCcKey}, Value::makeNumber(lane.cc));
		if (held(lane.param)) {
			item.set(std::string{kLaneKey}, encode_lane(lane.param));
		}
		midi.append(std::move(item));
	}
	return midi;
}

/// @p value at @p key in @p out, unless it holds nothing.
void set_unless_empty(Value& out, std::string_view key, Value value) {
	if (value.isMap() ? !value.entries().empty() : !value.items().empty()) {
		out.set(std::string{key}, std::move(value));
	}
}

} // namespace

Value encode_param_set(const DocParamManager& set, const CodecPlugins& plugins) {
	Value out = Value::makeMap();
	const plugin::ParamNaming* naming = naming_of(plugins, set.plugin);
	if (naming != nullptr) {
		out.set(std::string{kPluginKey}, Value::makeScalar(std::string{naming->plugin.name}));
	}
	set_unless_empty(out, kLanesKey, encode_lanes(set, naming));
	set_unless_empty(out, kCablesKey, encode_cables(set, plugins));
	set_unless_empty(out, kCableDepthsKey, encode_cable_depths(set, plugins));
	if (set.expression) {
		Value expression =
		    encode_named(*set.expression, [](plugin::ParamId id) { return element_name(kExpressionWrittenNames, id); });
		merge_kept(expression, set.extras, kExpressionKey);
		out.set(std::string{kExpressionKey}, std::move(expression));
	}
	if (set.arp) {
		Value arp = encode_named(*set.arp, [](plugin::ParamId id) { return element_name(arp::kElementNames, id); });
		merge_kept(arp, set.extras, kArpKey);
		out.set(std::string{kArpKey}, std::move(arp));
	}
	set_unless_empty(out, kMidiKey, encode_midi(set));
	for (const auto& [key, value] : set.extras.entries()) {
		if (std::ranges::find(kMergedKeys, key) == kMergedKeys.end()) {
			out.set(key, value);
		}
	}
	return out;
}

Value encode_baseline_table(const DocBaselines& table, const plugin::ParamNaming* naming, const CodecPlugins& plugins) {
	Value out = Value::makeMap();
	Value params = Value::makeMap();
	if (naming != nullptr) {
		for (const auto& [id, value] : table.params) {
			const std::string_view name = param_name(*naming, id);
			if (value != 0 && !name.empty()) {
				params.set(std::string{name}, Value::makeNumber(value));
			}
		}
	}
	if (!params.entries().empty()) {
		out.set(std::string{kParamsKey}, std::move(params));
	}
	Value routes = Value::makeMap();
	for (const auto& [depth, baseline] : table.routes) {
		const std::string route = route_name(plugins, depth);
		if (route.empty() || (baseline.amount == 0 && baseline.polarity != 0)) {
			continue;
		}
		Value entry = Value::makeMap();
		if (baseline.amount != 0) {
			entry.set(std::string{kAmountKey}, Value::makeNumber(baseline.amount));
		}
		if (baseline.polarity == 0) {
			entry.set(std::string{kPolarityKey}, Value::makeScalar(std::string{polarity_word(0)}));
		}
		routes.set(route, std::move(entry));
	}
	if (!routes.entries().empty()) {
		out.set(std::string{kRoutesKey}, std::move(routes));
	}
	Value ccs = Value::makeArray();
	for (const auto& [cc, value] : table.ccs) {
		if (value != 0) {
			Value entry = Value::makeMap();
			entry.set(std::string{kCcKey}, Value::makeNumber(cc));
			entry.set(std::string{kValueKey}, Value::makeNumber(value));
			ccs.append(std::move(entry));
		}
	}
	if (!ccs.items().empty()) {
		out.set(std::string{kCcsKey}, std::move(ccs));
	}
	return out;
}

// The song.

bool song_params_held(const void* member) {
	return static_cast<const SongDocument*>(member)->master_params != DocParamManager{};
}

void write_song_params(const void* member, sch::Writer& out, const sch::WalkContext& context) {
	const auto& song = *static_cast<const SongDocument*>(member);
	write_set(song_params_held(member) ? &song.master_params : nullptr, out, context);
}

sch::PluginRead read_song_params(void* member, const Value& node, sch::WalkContext& context) {
	auto& song = *static_cast<SongDocument*>(member);
	return read_set_node(node, context, [&](DocParamManager set) { song.master_params = std::move(set); });
}

bool song_baselines_held(const void* member) {
	return static_cast<const SongDocument*>(member)->baselines.of(OwnerId::song()) != nullptr;
}

void write_song_baselines(const void* member, sch::Writer& out, const sch::WalkContext& context) {
	const auto& song = *static_cast<const SongDocument*>(member);
	write_table(song.baselines.of(OwnerId::song()), baseline_naming(*clean(context).plugins, "song"), out, context);
}

sch::PluginRead read_song_baselines(void* member, const Value& node, sch::WalkContext& context) {
	auto& song = *static_cast<SongDocument*>(member);
	return read_baselines_node(node, context, baseline_naming(*clean(context).plugins, "song"), song.baselines,
	                           OwnerId::song());
}

// An output.

bool output_params_held(const void* member) {
	const ConstOutputView& view = output_view(member);
	return view.sets->find(output_owner(view), std::nullopt) != nullptr;
}

void write_output_params(const void* member, sch::Writer& out, const sch::WalkContext& context) {
	const ConstOutputView& view = output_view(member);
	write_set(view.sets->find(output_owner(view), std::nullopt), out, context);
}

sch::PluginRead read_output_params(void* member, const Value& node, sch::WalkContext& context) {
	const auto& view = *static_cast<OutputView*>(member);
	return read_set_node(node, context, [&](DocParamManager set) {
		place_backed(*view.sets, OwnerId::instrument(view.entry->id), std::nullopt, std::move(set));
	});
}

bool output_baselines_held(const void* member) {
	const ConstOutputView& view = output_view(member);
	return view.baselines->of(output_owner(view)) != nullptr;
}

void write_output_baselines(const void* member, sch::Writer& out, const sch::WalkContext& context) {
	const ConstOutputView& view = output_view(member);
	write_table(view.baselines->of(output_owner(view)), baseline_naming(*clean(context).plugins, view.entry->element),
	            out, context);
}

sch::PluginRead read_output_baselines(void* member, const Value& node, sch::WalkContext& context) {
	const auto& view = *static_cast<OutputView*>(member);
	return read_baselines_node(node, context, baseline_naming(*clean(context).plugins, view.entry->element),
	                           *view.baselines, OwnerId::instrument(view.entry->id));
}

// A sound drum.

bool drum_params_held(const void* member) {
	const ConstDrumView& view = drum_view(member);
	return view.sets->find(drum_owner(view), std::nullopt) != nullptr;
}

void write_drum_params(const void* member, sch::Writer& out, const sch::WalkContext& context) {
	const ConstDrumView& view = drum_view(member);
	write_set(view.sets->find(drum_owner(view), std::nullopt), out, context);
}

sch::PluginRead read_drum_params(void* member, const Value& node, sch::WalkContext& context) {
	const auto& view = *static_cast<DrumView*>(member);
	return read_set_node(node, context, [&](DocParamManager set) {
		place_backed(*view.sets, OwnerId::drum(view.entry->id), std::nullopt, std::move(set));
	});
}

bool drum_baselines_held(const void* member) {
	const ConstDrumView& view = drum_view(member);
	return view.baselines->of(drum_owner(view)) != nullptr;
}

void write_drum_baselines(const void* member, sch::Writer& out, const sch::WalkContext& context) {
	const ConstDrumView& view = drum_view(member);
	write_table(view.baselines->of(drum_owner(view)), baseline_naming(*clean(context).plugins, "sound"), out, context);
}

sch::PluginRead read_drum_baselines(void* member, const Value& node, sch::WalkContext& context) {
	const auto& view = *static_cast<DrumView*>(member);
	return read_baselines_node(node, context, baseline_naming(*clean(context).plugins, "sound"), *view.baselines,
	                           OwnerId::drum(view.entry->id));
}

// A clip and its kit rows.

bool clip_params_held(const void* member) {
	return clip_set(*static_cast<const ConstClipView*>(member)) != nullptr;
}

void write_clip_params(const void* member, sch::Writer& out, const sch::WalkContext& context) {
	write_set(clip_set(*static_cast<const ConstClipView*>(member)), out, context);
}

sch::PluginRead read_clip_params(void* member, const Value& node, sch::WalkContext& context) {
	const auto& view = *static_cast<ClipView*>(member);
	return read_set_node(node, context, [&](DocParamManager set) {
		const uint32_t id = view.entry->id;
		// A synth's or kit's clip set is over its track; it names its instrument's or chain's plugin
		if (!view.entry->audio && (view.entry->in_kit || !set.plugin.name.empty())) {
			place_backed(*view.sets, OwnerId::instrument(view.entry->track), id, std::move(set));
			return;
		}
		const EditGuard guard{ModelEdit::PARAM_STORE};
		view.own->by_id[id] = std::move(set);
	});
}

bool row_params_held(const void* member) {
	return static_cast<const ConstRowView*>(member)->set != nullptr;
}

void write_row_params(const void* member, sch::Writer& out, const sch::WalkContext& context) {
	write_set(static_cast<const ConstRowView*>(member)->set, out, context);
}

sch::PluginRead read_row_params(void* member, const Value& node, sch::WalkContext& context) {
	const auto& view = *static_cast<RowView*>(member);
	return read_set_node(node, context, [&](DocParamManager set) {
		if (!view.row->kit_row) {
			context.note(LoadNote::Kind::UnknownKeyDropped); // a set of a row with no drum is no one's
			return;
		}
		view.rows->emplace_back(*view.row->kit_row, std::move(set));
	});
}

} // namespace deluge::project::schema

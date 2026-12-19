#include "clean/clean_check.h"

#include "controls_test_plugins.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/sound_state.h"
#include "project/clean_codec.h"
#include "project/controller_mapping.h"
#include "project/document.h"
#include "project/instrument_slot.h"
#include "project/main_keys.h"
#include "project/preset_document.h"
#include "project/song_codec.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "serialization/schema/report.h"
#include "serialization/value.h"
#include "serialization/write_json.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deluge::project {
namespace {

using serialization::Value;
namespace sch = serialization::schema;

constexpr std::string_view kFirmware = "c2.0.0-dev";

const CodecPlugins& plugins() {
	static const CodecPlugins held = test::test_plugins();
	return held;
}

std::string joined(const std::string& path, std::string_view step) {
	return path.empty() ? std::string{step} : path + "/" + std::string{step};
}

/// Every path at which @p a and @p b differ: a scalar's text or kind, a map's keys, a list's length.
void differences(const Value& a, const Value& b, const std::string& path, std::vector<std::string>& found) {
	if (a.type() != b.type()) {
		found.push_back(path);
		return;
	}
	if (a.is_scalar()) {
		if (!(a == b)) {
			found.push_back(path);
		}
		return;
	}
	if (a.is_array()) {
		if (a.items().size() != b.items().size()) {
			found.push_back(path);
			return;
		}
		for (std::size_t i = 0; i < a.items().size(); ++i) {
			differences(a.items()[i], b.items()[i], joined(path, std::to_string(i)), found);
		}
		return;
	}
	const auto& ea = a.entries();
	const auto& eb = b.entries();
	if (ea.size() != eb.size()
	    || !std::ranges::equal(ea, eb, {}, &std::pair<std::string, Value>::first,
	                           &std::pair<std::string, Value>::first)) {
		found.push_back(path);
		return;
	}
	for (std::size_t i = 0; i < ea.size(); ++i) {
		differences(ea[i].second, eb[i].second, joined(path, ea[i].first), found);
	}
}

/// Whether @p note is of a main key a record keeps (project/main_keys.h): a key the firmware's own save writes that
/// the schema does not know yet, kept by design.
bool kept_main_key(const sch::LoadNote& note) {
	const std::string_view path = note.path;
	const std::string_view key = path.substr(path.rfind('/') + 1);
	// A main key is kept on the record that owns it, never inside its param state
	constexpr std::array kParamStateSegments{std::string_view{"params"}, std::string_view{"ownParams"},
	                                         std::string_view{"baselines"}};
	const bool in_param_state = std::ranges::any_of(std::views::split(path, '/'), [&](const auto& segment) {
		return std::ranges::contains(kParamStateSegments, std::string_view{segment.begin(), segment.end()});
	});
	return note.kind == sch::LoadNote::Kind::UnknownKeyKept && !in_param_state
	       && (key == kClipParamsKey || std::ranges::contains(kMainKeys, key, &MainKey::key));
}

/// The clamped paths of @p report, or the first note of any other kind but a kept main key's.
std::expected<std::vector<std::string>, std::string> clamped_in(const sch::LoadReport& report) {
	std::vector<std::string> clamped;
	for (const sch::LoadNote& note : report.notes) {
		if (kept_main_key(note)) {
			continue;
		}
		if (note.kind != sch::LoadNote::Kind::Clamped) {
			return std::unexpected("its clean load noted something other than a clamp at " + note.path);
		}
		clamped.push_back(note.path);
	}
	return clamped;
}

/// @p slot with its sound's recall cleared: the settings it keeps for its other synth modes, which a load reads from an
/// old file but no save writes (the firmware's own save writes each mode's settings only), so no format holds them.
void forget_recall(std::optional<InstrumentSlot>& slot) {
	if (!slot) {
		return;
	}
	if (const auto* sound = slot->state.as<instruments::classic::DelugeSynth>()) {
		instruments::classic::SoundState kept = *sound;
		kept.recall = {};
		slot->state = plugin::StateHandle::of<instruments::classic::DelugeSynth>(std::move(kept));
	}
}

/// @p document with every sound's recall cleared (forget_recall): what a document holds that a format can. Songs and
/// presets alike; that a load keeps the recall the engine keeps is model-decode-diff's to check.
template <typename R>
R held_by_a_format(R document) {
	for (auto& [id, output] : document.outputs) {
		forget_recall(output.instrument.write());
	}
	for (auto& [id, drum] : document.drums) {
		forget_recall(drum.instrument.write());
	}
	return document;
}

/// That @p before and @p after hold the same record but at @p clamped, and that @p after's clean save is stable.
template <typename R, typename Encode, typename Decode>
std::expected<void, std::string> survives(const R& before, const R& after, const std::vector<std::string>& clamped,
                                          Encode encode, Decode decode) {
	const Value wrote = encode(before);
	const Value rewrote = encode(after);
	std::vector<std::string> differ;
	differences(wrote, rewrote, {}, differ);
	for (const std::string& path : differ) {
		if (!std::ranges::contains(clamped, path)) {
			return std::unexpected("changed at " + path + ", which the load did not clamp");
		}
	}
	if (clamped.empty() && !(held_by_a_format(after) == held_by_a_format(before))) {
		return std::unexpected("its model changed through the clean format");
	}
	const std::string text = serialization::write_json(rewrote);
	auto again = decode(*serialization::parse_json(text));
	if (!again || !std::ranges::all_of(again->report.notes, kept_main_key)
	    || serialization::write_json(encode(again->value)) != text) {
		return std::unexpected("a second clean save does not read back the same");
	}
	return {};
}

} // namespace

std::expected<CleanSummary, std::string> check_clean(std::string_view text, bool is_json, const CleanFaults& faults) {
	auto parsed = is_json ? serialization::parse_json(text) : serialization::parse_xml(text);
	if (!parsed) {
		return std::unexpected("does not parse");
	}
	auto legacy = decode_song(*parsed, is_json ? SongSource::NextJson : SongSource::MainXml, plugins());
	if (!legacy) {
		return std::unexpected("has no song");
	}
	Value clean = encode_clean(*legacy, kFirmware, plugins());
	if (faults.on_encoded) {
		faults.on_encoded(clean);
	}
	auto back = decode_clean(*serialization::parse_json(serialization::write_json(clean)), plugins());
	if (!back) {
		return std::unexpected("its clean save does not load, at " + back.error().path);
	}
	if (faults.on_decoded) {
		faults.on_decoded(back->value);
	}
	auto clamped = clamped_in(back->report);
	if (!clamped) {
		return std::unexpected(clamped.error());
	}
	const auto encode_song = [](const SongDocument& song) { return encode_clean(song, kFirmware, plugins()); };
	const auto decode_song_text = [](const Value& root) { return decode_clean(root, plugins()); };
	if (auto kept = survives(*legacy, back->value, *clamped, encode_song, decode_song_text); !kept) {
		return std::unexpected(kept.error());
	}
	CleanSummary summary{.clamped = std::move(*clamped)};

	const int32_t magnitude = legacy->transport.input_tick_magnitude();
	const auto encode_preset = [&](const PresetDocument& preset) {
		return encode_preset_clean(preset, magnitude, kFirmware, plugins());
	};
	const auto decode_preset = [](const Value& root) { return decode_preset_clean(root, plugins()); };
	for (const SongDocument::OutputEntry& entry : legacy->output_order) {
		const PresetDocument preset = extract_preset(*legacy, entry.id);
		auto read = decode_preset(*serialization::parse_json(serialization::write_json(encode_preset(preset))));
		if (!read) {
			return std::unexpected("output " + std::to_string(entry.id) + " as a preset does not load, at "
			                       + read.error().path);
		}
		auto preset_clamped = clamped_in(read->report);
		if (!preset_clamped) {
			return std::unexpected("output " + std::to_string(entry.id) + " as a preset: " + preset_clamped.error());
		}
		if (auto kept = survives(preset, read->value, *preset_clamped, encode_preset, decode_preset); !kept) {
			return std::unexpected("output " + std::to_string(entry.id) + " as a preset " + kept.error());
		}
		++summary.presets;
	}
	return summary;
}

std::expected<CleanSummary, std::string> check_clean_preset(std::string_view text, bool is_json) {
	auto parsed = is_json ? serialization::parse_json(text) : serialization::parse_xml(text);
	if (!parsed) {
		return std::unexpected("does not parse");
	}
	// A preset read alone is read into a song of the default tick magnitude.
	constexpr int32_t kMagnitude = 1;
	auto legacy = decode_preset(*parsed, plugins(), kMagnitude);
	if (!legacy) {
		return std::unexpected("has no preset");
	}
	const auto encode = [](const PresetDocument& preset) {
		return encode_preset_clean(preset, kMagnitude, kFirmware, plugins());
	};
	const auto decode = [](const Value& root) { return decode_preset_clean(root, plugins()); };
	auto back = decode(*serialization::parse_json(serialization::write_json(encode(*legacy))));
	if (!back) {
		return std::unexpected("its clean save does not load, at " + back.error().path);
	}
	auto clamped = clamped_in(back->report);
	if (!clamped) {
		return std::unexpected(clamped.error());
	}
	if (auto kept = survives(*legacy, back->value, *clamped, encode, decode); !kept) {
		return std::unexpected(kept.error());
	}
	return CleanSummary{.clamped = std::move(*clamped), .presets = 1};
}

} // namespace deluge::project

#pragma once

/// @file
/// @brief The outputs' and drums' schema: one list of outputs in the song's order, each a record of its kind; a kit's
/// drums inside it, each a record of its kind; instrument slots, controls and chains as their records and nodes.

#include "project/audio_input.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/controller_mapping.h"
#include "project/cv_mode.h"
#include "project/doc_drum.h"
#include "project/doc_output.h"
#include "project/document.h"
#include "project/drum_type.h"
#include "project/instrument_slot.h"
#include "project/midi_command.h"
#include "project/parts.h"
#include "project/schema/arp_schema.h"
#include "project/schema/param_schema.h"
#include "project/schema/param_target_schema.h"
#include "project/schema/plugin_nodes.h"
#include "project/schema/values_schema.h"
#include "project/structure_codec.h"
#include "serialization/schema/containers.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/function_ref.h"
#include "serialization/schema/typed_ops.h"

import std.compat;

namespace deluge::serialization::schema::detail {

/// A record's array of shared entries (project/parts.h): read in order, an item appended as a fresh entry.
template <typename V>
struct ListTraits<project::PartArray<V>> {
	using C = project::PartArray<V>;
	static void for_each(const C& array, FunctionRef<void(const V&)> visit) {
		for (const V& item : array) {
			visit(item);
		}
	}
	static void clear(C& array) { array.clear(); }
	static Appended append(C& array, std::size_t /*index*/, std::size_t /*alternative*/, FunctionRef<void(V&)> fill) {
		array.push_back(V{});
		fill(array.write(array.size() - 1));
		return Appended::Yes;
	}
	static constexpr ListOps kOps = list_ops_of<&for_each, &clear, &append>();
};

} // namespace deluge::serialization::schema::detail

namespace deluge::project::schema {

namespace sch = deluge::serialization::schema;

/// @brief One output of a document, as the output list walks it; @c drums is the document's drum map.
struct OutputView {
	SongDocument::OutputEntry* entry;
	DocOutput* output;
	std::map<uint32_t, DocDrum>* drums;
	BackedParams* sets;   ///< the document's clipless and clip sets, which its own and its drums' are read into
	Baselines* baselines; ///< the document's baselines, which its own and its drums' are read into
};
/// @brief One output of a document, as the output list reads it.
struct ConstOutputView {
	const SongDocument::OutputEntry* entry;
	const DocOutput* output;
	const std::map<uint32_t, DocDrum>* drums;
	const BackedParams* sets;
	const Baselines* baselines;
};
/// @brief One drum of a kit, as the drum list walks it.
struct DrumView {
	SongDocument::DrumEntry* entry;
	DocDrum* drum;
	BackedParams* sets;
	Baselines* baselines;
};
/// @brief One drum of a kit, as the drum list reads it.
struct ConstDrumView {
	const SongDocument::DrumEntry* entry;
	const DocDrum* drum;
	const BackedParams* sets;
	const Baselines* baselines;
};

inline constexpr std::array<std::string_view, 3> kAudioTrackModeWords{"player", "sampler", "looper"};
inline constexpr std::array<std::string_view, 4> kModKnobCcWords{"none", "number", "bend", "aftertouch"};
inline constexpr std::array<std::string_view, 5> kCvModeWords{"off", "pitch", "mod", "aftertouch", "velocity"};
static_assert(kModKnobCcWords.size() == std::to_underlying(ModKnobCc::Kind::AFTERTOUCH) + 1);
static_assert(kCvModeWords.size() == std::to_underlying(CVMode::VELOCITY) + 1);

namespace output_detail {

using Label = std::pair<uint8_t, std::string>;

inline constexpr std::array kCcLabelFields{sch::scalar<&Label::first>("cc", {.min = 0, .max = kNumRealCcNumbers - 1}),
                                           sch::scalar<&Label::second>("label")};
inline constexpr std::array kModKnobCcFields{
    sch::scalar<&ModKnobCc::kind>("kind", {.words = kModKnobCcWords}),
    sch::scalar<&ModKnobCc::number>("number"),
};
inline constexpr std::array kControllerMappingFields{
    sch::scalar_at<ControllerMapping, ControllerMapping, [](auto& m) -> auto& { return m.control.button; }>("button"),
    sch::scalar_at<ControllerMapping, ControllerMapping, [](auto& m) -> auto& { return m.control.knob; }>("knob"),
    sch::record<&ControllerMapping::target>("target", kParamTargetDesc),
};
inline constexpr std::array kInstrumentSlotFields{
    sch::scalar<&InstrumentSlot::plugin>("plugin"),
    sch::record<&InstrumentSlot::routing>("routing", kSoundRoutingDesc),
    sch::plugin_with("state", sch::kSelf, kInstrumentStateOps),
};

} // namespace output_detail

inline constexpr sch::RecordDesc kCcLabelDesc = sch::closed_record<output_detail::kCcLabelFields>("ccLabel");
inline constexpr sch::RecordDesc kModKnobCcDesc =
    sch::open_record<&ModKnobCc::extras, output_detail::kModKnobCcFields>("modKnobCc");
inline constexpr sch::RecordDesc kControllerMappingDesc =
    sch::open_record<&ControllerMapping::extras, output_detail::kControllerMappingFields>("controllerMapping");
inline constexpr sch::RecordDesc kInstrumentSlotDesc =
    sch::open_record<&InstrumentSlot::extras, output_detail::kInstrumentSlotFields>("instrumentSlot");

namespace output_detail {

inline constexpr sch::FieldDesc kSlot = sch::value_record(kInstrumentSlotDesc);
inline constexpr sch::FieldDesc kArp = sch::value_record(kArpDesc);
inline constexpr sch::FieldDesc kControl = sch::value_record(kControllerMappingDesc);
inline constexpr sch::FieldDesc kChain = sch::value_plugin(kTrackChainOps);
inline constexpr sch::FieldDesc kCcLabel = sch::value_record(kCcLabelDesc);
inline constexpr sch::FieldDesc kModKnobCc = sch::value_record(kModKnobCcDesc);
inline constexpr sch::FieldDesc kOutputId = sch::value_scalar<uint32_t>();

// The drums.

template <auto Project>
[[nodiscard]] constexpr sch::FieldDesc drum_scalar(std::string_view key, sch::ScalarRule rule = {}) {
	return sch::scalar_at<ConstDrumView, DrumView, Project>(key, rule);
}
inline constexpr auto kDrumControls = [](auto& view) -> auto& { return payload_of(view.drum->controls); };

inline constexpr std::array kDrumCommonFields{
    drum_scalar<[](auto& view) -> auto& { return view.entry->id; }>("id"),
    drum_scalar<[](auto& view) -> auto& { return payload_of(view.drum->identity).name; }>("name"),
};
inline constexpr std::array kDrumArpField{
    sch::optional_at<ConstDrumView, DrumView, [](auto& view) -> auto& { return payload_of(view.drum->arp); }>("arp",
	                                                                                                          kArp),
};
inline constexpr std::array kSoundDrumOwnFields{
    drum_scalar<[](auto& view) -> auto& { return payload_of(view.drum->identity).path; }>("folder"),
    sch::optional_at<ConstDrumView, DrumView, [](auto& view) -> auto& { return payload_of(view.drum->instrument); }>(
        "instrument", kSlot),
    sch::list_with("controls", sch::kProjectedAccess<ConstDrumView, DrumView, kDrumControls>,
	               *sch::kList<std::vector<ControllerMapping>>, kControl),
};
inline constexpr std::array kChannelDrumFields{
    drum_scalar<[](auto& view) -> auto& { return payload_of(view.drum->identity).channel; }>("channel"),
};
inline constexpr std::array kNoteDrumFields{
    drum_scalar<[](auto& view) -> auto& { return payload_of(view.drum->identity).note; }>("note",
	                                                                                      {.min = 0, .max = 127}),
};

/// A sound drum's param state, read after its id (a plugin field is read after the record's other keys).
inline constexpr std::array kSoundDrumParamFields{
    sch::plugin_with("baselines", sch::kSelf, kDrumBaselinesOps),
    sch::plugin_with("ownParams", sch::kSelf, kDrumParamsOps),
};
inline constexpr auto kSoundDrumFields =
    sch::join(kDrumCommonFields, kSoundDrumOwnFields, kDrumArpField, kSoundDrumParamFields);
inline constexpr auto kMidiDrumFields =
    sch::join(kDrumCommonFields, kChannelDrumFields, kNoteDrumFields, kDrumArpField);
inline constexpr auto kGateDrumFields = sch::join(kDrumCommonFields, kChannelDrumFields, kDrumArpField);
static_assert(sch::keys_unique(kSoundDrumFields) && sch::keys_unique(kMidiDrumFields)
              && sch::keys_unique(kGateDrumFields));

inline constexpr auto kDrumExtras = [](auto& view) -> auto& { return payload_of(view.drum->extras); };

} // namespace output_detail

inline constexpr sch::RecordDesc kSoundDrumDesc =
    sch::open_record_at<ConstDrumView, DrumView, output_detail::kDrumExtras, output_detail::kSoundDrumFields>(
        "soundDrum");
inline constexpr sch::RecordDesc kMidiDrumDesc =
    sch::open_record_at<ConstDrumView, DrumView, output_detail::kDrumExtras, output_detail::kMidiDrumFields>(
        "midiDrum");
inline constexpr sch::RecordDesc kGateDrumDesc =
    sch::open_record_at<ConstDrumView, DrumView, output_detail::kDrumExtras, output_detail::kGateDrumFields>(
        "gateDrum");

namespace output_detail {

/// The drum kinds, in DrumType's order: a drum's kind word is its element's.
inline constexpr std::array kDrumAlternatives{sch::Alternative{"sound", &kSoundDrumDesc},
                                              sch::Alternative{"midiOutput", &kMidiDrumDesc},
                                              sch::Alternative{"gateOutput", &kGateDrumDesc}};
inline constexpr std::array kDrumTypes{DrumType::SOUND, DrumType::MIDI, DrumType::GATE};

[[nodiscard]] inline std::size_t drum_kind(const ConstDrumView& view) {
	return static_cast<std::size_t>(std::to_underlying(view.drum->identity->drum_type));
}

inline void for_each_drum(const ConstOutputView& kit, sch::FunctionRef<void(const ConstDrumView&)> visit) {
	for (const SongDocument::DrumEntry& entry : kit.entry->drums) {
		const ConstDrumView view{
		    .entry = &entry, .drum = &kit.drums->at(entry.id), .sets = kit.sets, .baselines = kit.baselines};
		visit(view);
	}
}
inline void clear_drums(OutputView& kit) {
	for (const SongDocument::DrumEntry& entry : kit.entry->drums) {
		kit.drums->erase(entry.id);
	}
	kit.entry->drums.clear();
}
inline sch::Appended append_drum(OutputView& kit, std::size_t /*index*/, std::size_t kind,
                                 sch::FunctionRef<void(DrumView&)> fill) {
	SongDocument::DrumEntry entry{.element = std::string{kDrumAlternatives[kind].word}};
	DocDrum drum = DocDrum::with_identity({.drum_type = kDrumTypes[kind]});
	DrumView view{.entry = &entry, .drum = &drum, .sets = kit.sets, .baselines = kit.baselines};
	fill(view);
	if (kit.drums->contains(entry.id)) {
		return sch::Appended::DuplicateId;
	}
	kit.drums->emplace(entry.id, std::move(drum));
	kit.entry->drums.push_back(std::move(entry));
	return sch::Appended::Yes;
}

} // namespace output_detail

inline constexpr sch::VariantDesc kDrumKinds =
    sch::variant_ops_of<&output_detail::drum_kind, &sch::itself<ConstDrumView>, &sch::itself_made<DrumView>>(
        output_detail::kDrumAlternatives);
inline constexpr sch::ListOps kDrumListOps =
    sch::list_ops_of<&output_detail::for_each_drum, &output_detail::clear_drums, &output_detail::append_drum>();

namespace output_detail {

// The outputs.

inline constexpr sch::FieldDesc kDrum = sch::value_variant(kDrumKinds);

template <auto Project>
[[nodiscard]] constexpr sch::FieldDesc output_scalar(std::string_view key, sch::ScalarRule rule = {}) {
	return sch::scalar_at<ConstOutputView, OutputView, Project>(key, rule);
}
template <auto Project>
[[nodiscard]] constexpr sch::FieldDesc output_optional(std::string_view key, const sch::FieldDesc& value) {
	return sch::optional_at<ConstOutputView, OutputView, Project>(key, value);
}
inline constexpr auto kControls = [](auto& view) -> auto& { return payload_of(view.output->controls); };
inline constexpr auto kCcLabels = [](auto& view) -> auto& { return payload_of(view.output->device).cc_labels; };
inline constexpr auto kModKnobCcs = [](auto& view) -> auto& { return view.output->mod_knob_ccs; };

inline constexpr std::array kCommonFields{
    output_scalar<[](auto& view) -> auto& { return view.entry->id; }>("id"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->identity).name; }>("name"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->identity).colour; }>("colour"),
    output_scalar<[](auto& view) -> auto& { return view.output->mod_knob_mode; }>("modKnobMode"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->arrangement).muted_in_arrangement; }>(
        "mutedInArrangement"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->arrangement).soloing_in_arrangement; }>(
        "soloingInArrangement"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->arrangement).armed_for_recording; }>(
        "armedForRecording"),
    output_scalar<[](auto& view) -> auto& { return view.output->track_link; }>("trackLink"),
};
inline constexpr std::array kPresetFields{
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->identity).dir_path; }>("folder"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->identity).default_velocity; }>(
        "defaultVelocity", {.min = 0, .max = 127, .words = {}}),
};
inline constexpr std::array kControlsField{
    sch::list_with("controls", sch::kProjectedAccess<ConstOutputView, OutputView, kControls>,
	               *sch::kList<std::vector<ControllerMapping>>, kControl),
};
inline constexpr std::array kEffectsField{
    output_optional<[](auto& view) -> auto& { return payload_of(view.output->effects); }>("effects", kChain),
};
inline constexpr std::array kSoundOwnFields{
    output_optional<[](auto& view) -> auto& { return payload_of(view.output->instrument); }>("instrument", kSlot),
    output_optional<[](auto& view) -> auto& { return payload_of(view.output->arp); }>("arp", kArp),
};
inline constexpr std::array kKitOwnFields{
    sch::list_with("drums", sch::kSelf, kDrumListOps, kDrum, "id"),
    output_optional<[](auto& view) -> auto& { return view.output->selected_drum; }>("selectedDrum", kOutputId),
};
/// A melodic track's clipless bend ranges.
inline constexpr std::array kBendRangeFields{
    output_optional<[](auto& view) -> auto& { return view.output->bend_range; }>("bendRange",
	                                                                             values_detail::kBendRange),
    output_optional<[](auto& view) -> auto& { return view.output->bend_range_mpe; }>("bendRangeMPE",
	                                                                                 values_detail::kBendRange),
};
inline constexpr std::array kAudioTrackOwnFields{
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->audio).audio_mode; }>(
        "audioMode", {.words = kAudioTrackModeWords}),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->audio).input_channel; }>(
        "inputChannel", {.words = kInputChannelWords}),
    output_optional<[](auto& view) -> auto& { return payload_of(view.output->audio).recording_from_output_id; }>(
        "recordingFromOutput", kOutputId),
};
inline constexpr std::array kMidiOwnFields{
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->device).channel; }>("channel"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->device).channel_suffix; }>("channelSuffix"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->device).device_definition_file_name; }>(
        "deviceDefinitionFile"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->device).collapse_aftertouch; }>(
        "collapseAftertouch"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->device).collapse_mpe; }>("collapseMpe"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->device).output_mpe_y; }>("outputMpeY"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->device).hide_unlabeled_cc; }>(
        "hideUnlabeledCc"),
    sch::list_with("ccLabels", sch::kProjectedAccess<ConstOutputView, OutputView, kCcLabels>,
	               *sch::kList<std::map<uint8_t, std::string>>, kCcLabel, "cc"),
    sch::list_with("modKnobCcs", sch::kProjectedAccess<ConstOutputView, OutputView, kModKnobCcs>,
	               *sch::kList<PartArray<ModKnobCc>>, kModKnobCc),
};
inline constexpr std::array kCvOwnFields{
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->device).channel; }>("channel"),
    output_scalar<[](auto& view) -> auto& { return payload_of(view.output->device).cv2_source; }>(
        "cv2Source", {.words = kCvModeWords}),
};

/// An output's param state, read after its id (a plugin field is read after the record's other keys).
inline constexpr std::array kParamStateFields{
    sch::plugin_with("baselines", sch::kSelf, kOutputBaselinesOps),
    sch::plugin_with("ownParams", sch::kSelf, kOutputParamsOps),
};
inline constexpr auto kSoundFields =
    sch::join(kCommonFields, kPresetFields, kSoundOwnFields, kControlsField, kBendRangeFields, kParamStateFields);
inline constexpr auto kKitFields =
    sch::join(kCommonFields, kPresetFields, kControlsField, kEffectsField, kKitOwnFields, kParamStateFields);
inline constexpr auto kAudioTrackFields =
    sch::join(kCommonFields, kAudioTrackOwnFields, kControlsField, kEffectsField, kParamStateFields);
inline constexpr auto kMidiFields =
    sch::join(kCommonFields, kPresetFields, kMidiOwnFields, kBendRangeFields, kParamStateFields);
inline constexpr auto kCvFields = sch::join(kCommonFields, kPresetFields, kCvOwnFields, kBendRangeFields);
static_assert(sch::keys_unique(kSoundFields) && sch::keys_unique(kKitFields) && sch::keys_unique(kAudioTrackFields)
              && sch::keys_unique(kMidiFields) && sch::keys_unique(kCvFields));

inline constexpr auto kOutputExtras = [](auto& view) -> auto& { return payload_of(view.output->extras); };

} // namespace output_detail

inline constexpr sch::RecordDesc kSoundOutputDesc =
    sch::open_record_at<ConstOutputView, OutputView, output_detail::kOutputExtras, output_detail::kSoundFields>(
        "soundOutput");
inline constexpr sch::RecordDesc kKitOutputDesc =
    sch::open_record_at<ConstOutputView, OutputView, output_detail::kOutputExtras, output_detail::kKitFields>(
        "kitOutput");
inline constexpr sch::RecordDesc kAudioTrackDesc =
    sch::open_record_at<ConstOutputView, OutputView, output_detail::kOutputExtras, output_detail::kAudioTrackFields>(
        "audioTrack");
inline constexpr sch::RecordDesc kMidiOutputDesc =
    sch::open_record_at<ConstOutputView, OutputView, output_detail::kOutputExtras, output_detail::kMidiFields>(
        "midiOutput");
inline constexpr sch::RecordDesc kCvOutputDesc =
    sch::open_record_at<ConstOutputView, OutputView, output_detail::kOutputExtras, output_detail::kCvFields>(
        "cvOutput");

namespace output_detail {

/// The output kinds: the element words the model holds. The three MIDI words share one record.
inline constexpr std::array kOutputAlternatives{
    sch::Alternative{"sound", &kSoundOutputDesc},      sch::Alternative{"kit", &kKitOutputDesc},
    sch::Alternative{"audioTrack", &kAudioTrackDesc},  sch::Alternative{"midi", &kMidiOutputDesc},
    sch::Alternative{"midiChannel", &kMidiOutputDesc}, sch::Alternative{"mpeZone", &kMidiOutputDesc},
    sch::Alternative{"cvChannel", &kCvOutputDesc},
};

[[nodiscard]] inline std::size_t output_kind(const ConstOutputView& view) {
	const std::string& element = view.entry->element;
	const auto kind = std::ranges::find(kOutputAlternatives, std::string_view{element}, &sch::Alternative::word);
	return static_cast<std::size_t>(kind - kOutputAlternatives.begin());
}

} // namespace output_detail

inline constexpr sch::VariantDesc kOutputKinds =
    sch::variant_ops_of<&output_detail::output_kind, &sch::itself<ConstOutputView>, &sch::itself_made<OutputView>>(
        output_detail::kOutputAlternatives);

/// @brief The output list over a document with `output_order`, `outputs` and `drums` (a SongDocument, a preset).
/// @tparam Document The document type.
/// @tparam Capacity The most outputs it holds.
template <typename Document, std::size_t Capacity = std::numeric_limits<std::size_t>::max()>
struct OutputList {
	static void for_each(const Document& document, sch::FunctionRef<void(const ConstOutputView&)> visit) {
		for (const SongDocument::OutputEntry& entry : document.output_order) {
			const ConstOutputView view{&entry, &document.outputs.at(entry.id), &document.drums, &document.backed_params,
			                           &document.baselines};
			visit(view);
		}
	}
	static void clear(Document& document) {
		document.output_order.clear();
		document.outputs.clear();
		document.drums.clear();
	}
	static sch::Appended append(Document& document, std::size_t index, std::size_t kind,
	                            sch::FunctionRef<void(OutputView&)> fill) {
		if (index >= Capacity) {
			return sch::Appended::Full;
		}
		SongDocument::OutputEntry entry{
		    .id = 0, .element = std::string{output_detail::kOutputAlternatives[kind].word}, .drums = {}};
		DocOutput output = new_output(entry.element);
		OutputView view{&entry, &output, &document.drums, &document.backed_params, &document.baselines};
		fill(view);
		if (document.outputs.contains(entry.id)) {
			return sch::Appended::DuplicateId;
		}
		document.outputs.emplace(entry.id, std::move(output));
		document.output_order.push_back(std::move(entry));
		return sch::Appended::Yes;
	}
	static constexpr sch::ListOps kOps = sch::list_ops_of<&for_each, &clear, &append>(Capacity);
};

/// @brief An output item: a record of the output's kind.
inline constexpr sch::FieldDesc kOutputItem = sch::value_variant(kOutputKinds);

/// @brief The song record's `outputs` field: the list over a SongDocument.
inline constexpr sch::FieldDesc kOutputsField =
    sch::list_with("outputs", sch::kSelf, OutputList<SongDocument>::kOps, kOutputItem, "id");

} // namespace deluge::project::schema

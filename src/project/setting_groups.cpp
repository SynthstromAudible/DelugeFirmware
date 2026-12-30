#include "plugin/types/arp.h"
#include "plugin/types/display_mapping.h"
#include "plugin/types/interpolation_mode.h"
#include "plugin/types/rate_tables.h"
#include "plugin/types/setting.h"
#include "plugin/types/setting_units.h"
#include "plugin/types/sync.h"
#include "plugin/types/voice_priority.h"
#include "project/arp_record.h"
#include "project/audio_input.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/clip_values.h"
#include "project/cv_mode.h"
#include "project/device_settings.h"
#include "project/doc_audio_clip.h"
#include "project/doc_clip.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/doc_output.h"
#include "project/fraction.h"
#include "project/instrument_slot.h"
#include "project/midi_command.h"
#include "project/note_address.h"
#include "project/reverb_settings.h"
#include "project/schema/arp_schema.h"
#include "project/schema/clip_schema.h"
#include "project/schema/values_schema.h"
#include "project/sequence_direction.h"
#include "project/setting_group.h"
#include "project/song.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"
#include "serialization/tree.h"

import std.compat;
import deluge.music.core;
import deluge.base.numeric.int_limits;
import deluge.base.text.number_format;
import deluge.serialization.schema;
import deluge.serialization.value;

namespace deluge::project {

namespace {
/// The menu-time tables: read when a menu or an Edit looks a setting up, never by the audio tier or an interrupt.
/// The device image places this namespace's data in SDRAM (linker/sdram_sections.x matches its name).
inline namespace menu_tables {

using plugin::SettingInfo;
using plugin::SettingKind;
using plugin::SettingUnits;
using plugin::UserScale;
using serialization::Value;

/// A fraction setting a menu shows as 0..50 (`kMaxMenuValue`), stored as the file's Q31.
constexpr UserScale kFiftyths{
    .user_min = 0, .user_max = 50, .stored_min = 0, .stored_max = base::numeric::kMaxOf<int32_t>};

constexpr SettingInfo integer(std::string_view path, int32_t min, int32_t max, int32_t default_value = 0,
                              UserScale user = {}, SettingUnits units = SettingUnits::None,
                              const plugin::SettingDescriptorExtras* extras = nullptr) {
	return SettingInfo{.path = path,
	                   .kind = SettingKind::Integer,
	                   .min = min,
	                   .max = max,
	                   .user = user,
	                   .default_value = default_value,
	                   .units = units,
	                   .extras = extras};
}

/// A fiftieths menu over a fraction the record holds as a float: it rounds the float, and stores through the scale.
constexpr plugin::SettingDescriptorExtras kFloatFractionExtras{
    .mapping = plugin::DisplayMapping::of_kind(plugin::DisplayMappingKind::FloatFraction)};
/// A param-style menu over a signed Q31, 0..50.
constexpr plugin::SettingDescriptorExtras kStandardExtras{
    .mapping = plugin::DisplayMapping::of_kind(plugin::DisplayMappingKind::Standard)};
constexpr SettingInfo boolean(std::string_view path, int32_t default_value = 0,
                              const plugin::SettingDescriptorExtras* extras = nullptr) {
	return SettingInfo{.path = path, .kind = SettingKind::Bool, .default_value = default_value, .extras = extras};
}
constexpr SettingInfo text(std::string_view path, const plugin::SettingDescriptorExtras* extras = nullptr) {
	return SettingInfo{.path = path, .kind = SettingKind::Text, .extras = extras};
}

using Instrument = plugin::SettingContext::Instrument;
/// A MIDI track: what has programs, a Y-axis CC, MPE collapsing and a device definition.
constexpr std::array<int32_t, 1> kMidiInstrument{std::to_underlying(Instrument::Midi)};
constexpr std::array kOnMidi{plugin::instrument_is(kMidiInstrument)};
constexpr plugin::SettingDescriptorExtras kOnMidiExtras{.applies_when = kOnMidi};
/// A synth, MIDI or CV track: its clip bends and plays in a direction as a whole (a kit's rows have their own bend
/// and direction, and an audio clip neither).
constexpr std::array<int32_t, 3> kMelodicTracks{
    std::to_underlying(Instrument::Synth), std::to_underlying(Instrument::Midi), std::to_underlying(Instrument::Cv)};
constexpr std::array kOnMelodicTrack{plugin::instrument_is(kMelodicTracks)};
constexpr plugin::SettingDescriptorExtras kOnMelodicTrackExtras{.applies_when = kOnMelodicTrack};
/// A clip that plays in a direction as a whole: a melodic track's, and a kit's, whose row shortcut sets the kit clip's
/// direction while affect-entire is on (an audio clip has none).
constexpr std::array<int32_t, 4> kDirectedClips{
    std::to_underlying(Instrument::Synth), std::to_underlying(Instrument::Midi), std::to_underlying(Instrument::Cv),
    std::to_underlying(Instrument::Kit)};
constexpr std::array kOnDirectedClip{plugin::instrument_is(kDirectedClips)};
constexpr plugin::SettingDescriptorExtras kOnDirectedClipExtras{.applies_when = kOnDirectedClip};

Value number(int64_t n) {
	return Value::make_integer(n);
}
std::optional<int32_t> integer_of(const Value& value) {
	return serialization::int_of(&value);
}

// ---------------------------------------------------------------------------------------------
// SONG

constexpr std::string_view kDisabledPrefix = "scales/disabled/";

/// The reverb models with filters of their own: mutable and digital.
constexpr std::array<int32_t, 2> kFilteredReverbModels{std::to_underlying(ReverbModel::MUTABLE),
                                                       std::to_underlying(ReverbModel::DIGITAL)};
constexpr std::array kReverbHasFilters{plugin::setting_is("reverb/model", kFilteredReverbModels)};
constexpr plugin::SettingDescriptorExtras kReverbFilterExtras{
    .mapping = plugin::DisplayMapping::of_kind(plugin::DisplayMappingKind::FloatFraction),
    .applies_when = kReverbHasFilters};
/// The reverb sidechain's menus show while it ducks at a set volume: a negative volume is automatic (the menu's -1
/// stores -21474836, a song's default another negative). Its attack and release menus are a step of the sidechain's
/// rate table, the stored rate the entry shifted.
constexpr std::array<int32_t, 1> kSetVolume{0};
constexpr std::array kReverbDucksAtSetVolume{plugin::setting_at_least("reverb/compressor/volume", kSetVolume)};
constexpr plugin::SettingDescriptorExtras kReverbSidechainAttackExtras{
    .mapping = {.kind = plugin::DisplayMappingKind::Table, .table_shift = 2, .table = plugin::kSidechainAttackRates},
    .applies_when = kReverbDucksAtSetVolume};
constexpr plugin::SettingDescriptorExtras kReverbSidechainReleaseExtras{
    .mapping = {.kind = plugin::DisplayMappingKind::Table, .table_shift = 3, .table = plugin::kSidechainReleaseRates},
    .applies_when = kReverbDucksAtSetVolume};
constexpr plugin::SettingDescriptorExtras kReverbSidechainShapeExtras{
    .mapping = plugin::DisplayMapping::of_kind(plugin::DisplayMappingKind::Standard),
    .applies_when = kReverbDucksAtSetVolume};
constexpr plugin::SettingDescriptorExtras kReverbSidechainSyncExtras{.applies_when = kReverbDucksAtSetVolume};
/// The reverb's pan menu, −25..25.
constexpr plugin::SettingDescriptorExtras kPanExtras{
    .mapping = plugin::DisplayMapping::of_kind(plugin::DisplayMappingKind::Pan)};

/// The song table: the fixed rows, then one `scales/disabled/<i>` row per preset scale. The scale paths are built
/// once, so the table's views stay valid for the program's life.
std::span<const SettingInfo> song_table() {
	static const std::vector<std::string> scale_paths = [] {
		std::vector<std::string> paths;
		paths.reserve(music::built_in_scales().size());
		for (std::size_t i = 0; i < music::built_in_scales().size(); i++) {
			paths.push_back(std::string{kDisabledPrefix} + deluge::base::text::int_text(i));
		}
		return paths;
	}();
	static const std::vector<SettingInfo> rows = [] {
		std::vector<SettingInfo> out{
		    integer("reverb/roomSize", 0, base::numeric::kMaxOf<int32_t>, q31_of(30.0f / 50), kFiftyths,
			        SettingUnits::None, &kFloatFractionExtras),
		    integer("reverb/dampening", 0, base::numeric::kMaxOf<int32_t>, q31_of(36.0f / 50), kFiftyths,
			        SettingUnits::None, &kFloatFractionExtras),
		    integer("reverb/width", 0, base::numeric::kMaxOf<int32_t>, base::numeric::kMaxOf<int32_t>, kFiftyths,
			        SettingUnits::None, &kFloatFractionExtras),
		    integer("reverb/hpf", 0, base::numeric::kMaxOf<int32_t>, 0, kFiftyths, SettingUnits::None,
			        &kReverbFilterExtras),
		    integer("reverb/lpf", 0, base::numeric::kMaxOf<int32_t>, base::numeric::kMaxOf<int32_t>, kFiftyths,
			        SettingUnits::None, &kReverbFilterExtras),
		    SettingInfo{.path = "reverb/pan",
			            .kind = SettingKind::Integer,
			            .min = base::numeric::kMinOf<int32_t>,
			            .max = base::numeric::kMaxOf<int32_t>,
			            .extras = &kPanExtras},
		    integer("reverb/model", 0, 2, 1),
		    SettingInfo{.path = "reverb/compressor/attack",
			            .kind = SettingKind::Integer,
			            .min = 0,
			            .max = base::numeric::kMaxOf<int32_t>,
			            .extras = &kReverbSidechainAttackExtras},
		    SettingInfo{.path = "reverb/compressor/release",
			            .kind = SettingKind::Integer,
			            .min = 0,
			            .max = base::numeric::kMaxOf<int32_t>,
			            .extras = &kReverbSidechainReleaseExtras},
		    // The volume (with -1 = automatic) truncates onto its menu; its menu keeps that mapping.
		    integer("reverb/compressor/volume", base::numeric::kMinOf<int32_t>, base::numeric::kMaxOf<int32_t>),
		    integer("reverb/compressor/shape", base::numeric::kMinOf<int32_t>, base::numeric::kMaxOf<int32_t>,
			        -601295438, {}, SettingUnits::None, &kReverbSidechainShapeExtras),
		    integer("reverb/compressor/syncLevel", 0, plugin::kMaxSyncLevel, 0, {}, SettingUnits::SyncLevel,
			        &kReverbSidechainSyncExtras),
		    integer("swingInterval", 0, plugin::kMaxSyncLevel, 0, {}, SettingUnits::SyncLevel),
		    // A clip's durable id; -1 = none.
		    integer("syncScalingClip", -1, base::numeric::kMaxOf<int32_t>, -1),
		};
		for (const std::string& path : scale_paths) {
			out.push_back(boolean(path));
		}
		return out;
	}();
	return rows;
}

/// The preset scale a `scales/disabled/<i>` path names, or nullopt.
std::optional<music::ScaleId> disabled_scale_of(std::string_view path) {
	if (!path.starts_with(kDisabledPrefix)) {
		return std::nullopt;
	}
	const std::optional<int64_t> index = plugin::whole_number(path.substr(kDisabledPrefix.size()));
	if (!index || *index < 0) {
		return std::nullopt;
	}
	return music::built_in_scales().at(static_cast<std::size_t>(*index));
}

std::optional<Value> read_song(const Song& song, std::string_view path) {
	const SongSettings& settings = *song.settings.get();
	const ReverbSettings& r = settings.reverb;
	if (path == "reverb/roomSize") {
		return number(q31_of(r.room_size));
	}
	if (path == "reverb/dampening") {
		return number(q31_of(r.damping));
	}
	if (path == "reverb/width") {
		return number(q31_of(r.width));
	}
	if (path == "reverb/hpf") {
		return number(q31_of(r.hpf));
	}
	if (path == "reverb/lpf") {
		return number(q31_of(r.lpf));
	}
	if (path == "reverb/pan") {
		return number(r.pan);
	}
	if (path == "reverb/model") {
		return number(std::to_underlying(r.model));
	}
	if (path == "reverb/compressor/attack") {
		return number(r.sidechain_attack);
	}
	if (path == "reverb/compressor/release") {
		return number(r.sidechain_release);
	}
	if (path == "reverb/compressor/volume") {
		return number(r.sidechain_volume);
	}
	if (path == "reverb/compressor/shape") {
		return number(r.sidechain_shape);
	}
	if (path == "reverb/compressor/syncLevel") {
		return number(plugin::index_of(r.sidechain_sync));
	}
	if (path == "swingInterval") {
		return number(plugin::index_of(settings.groove.swing_interval));
	}
	if (path == "syncScalingClip") {
		return number(settings.sync_scaling.clip_id ? int64_t{*settings.sync_scaling.clip_id} : -1);
	}
	if (const std::optional<music::ScaleId> scale = disabled_scale_of(path)) {
		return number(settings.disabled_scales.contains(*scale) ? 1 : 0);
	}
	return std::nullopt;
}

void write_song(Song& song, std::string_view path, int32_t v, Recorder by) {
	// The record is written only where the value changes it: a write that changes nothing makes no step
	SongSettings after = *song.settings.get();
	ReverbSettings& r = after.reverb;
	if (path == "syncScalingClip") {
		after.sync_scaling.clip_id = v < 0 ? std::nullopt : std::optional<uint32_t>{static_cast<uint32_t>(v)};
	}
	else if (path == "reverb/roomSize") {
		r.room_size = fraction_of(v);
	}
	else if (path == "reverb/dampening") {
		r.damping = fraction_of(v);
	}
	else if (path == "reverb/width") {
		r.width = fraction_of(v);
	}
	else if (path == "reverb/hpf") {
		r.hpf = fraction_of(v);
	}
	else if (path == "reverb/lpf") {
		r.lpf = fraction_of(v);
	}
	else if (path == "reverb/pan") {
		r.pan = v;
	}
	else if (path == "reverb/model") {
		r.model = static_cast<ReverbModel>(v);
	}
	else if (path == "reverb/compressor/attack") {
		r.sidechain_attack = v;
	}
	else if (path == "reverb/compressor/release") {
		r.sidechain_release = v;
	}
	else if (path == "reverb/compressor/volume") {
		r.sidechain_volume = v;
	}
	else if (path == "reverb/compressor/shape") {
		r.sidechain_shape = v;
	}
	else if (path == "reverb/compressor/syncLevel") {
		r.sidechain_sync = plugin::sync_level_from_index(v);
	}
	else if (path == "swingInterval") {
		after.groove.swing_interval = plugin::sync_level_from_index(v);
	}
	else if (const std::optional<music::ScaleId> scale = disabled_scale_of(path)) {
		if (v != 0) {
			after.disabled_scales.add(*scale);
		}
		else {
			after.disabled_scales.remove(*scale);
		}
	}
	if (after != *song.settings.get()) {
		*song.settings.write(by.sink<SongSettingsRecord>(song)) = std::move(after);
	}
}

// ---------------------------------------------------------------------------------------------
// TRACK and INSTRUMENT_DEVICE (on DocOutput)

/// A clipless melodic track's bend ranges' defaults: the factory's, as a clip's values.
constexpr int32_t kTrackBendRangeDefault = 2;
constexpr int32_t kTrackBendRangeMpeDefault = 48;

constexpr SettingInfo kTrackTable[] = {
    text("name"),
    // A melodic track's ranges while it has no clip (its expression set carries them to its first clip).
    integer("bendRange", 0, kMaxBendRange, kTrackBendRangeDefault, {}, SettingUnits::Semitones, &kOnMelodicTrackExtras),
    integer("bendRangeMPE", 0, kMaxBendRange, kTrackBendRangeMpeDefault, {}, SettingUnits::Semitones,
	        &kOnMelodicTrackExtras),
    // Track Link: the track's controls edit its baselines, every clip following.
    boolean("trackLink"),
};

/// The MIDI CCs an instrument's Y axis can go out as: its MPE Y (CC 74) or the mod wheel (CC 1).
constexpr std::string_view kMpeYChoices[] = {"74", "1"};

/// The highest channel word an instrument can hold: 16 channels, the two MPE zones, and the transpose sentinel.
constexpr int32_t kMaxChannelWord = 55;

/// The CV mode each of the second channel's menu steps stores: off, then the modes after pitch, which the menu skips.
constexpr std::array<uint8_t, 4> kCv2SourceModes{0, 2, 3, 4};
/// The CV instrument's channel word for both channels: the second channel is free for a source only then.
constexpr std::array<int32_t, 1> kBothCvChannels{2};
constexpr std::array<int32_t, 1> kCvInstrument{std::to_underlying(Instrument::Cv)};
constexpr std::array kCv2SourceConditions{plugin::instrument_is(kCvInstrument),
                                          plugin::setting_is("channel", kBothCvChannels)};
/// A mode the menu does not list (pitch) shows as the first step, off.
constexpr plugin::SettingDescriptorExtras kCv2SourceExtras{
    .mapping = {.kind = plugin::DisplayMappingKind::ChoiceOrder, .order = kCv2SourceModes},
    .applies_when = kCv2SourceConditions};

constexpr SettingInfo kInstrumentDeviceTable[] = {
    integer("channel", 0, kMaxChannelWord),
    integer("channelSuffix", -1, 25, -1),
    text("deviceDefinitionFileName", &kOnMidiExtras),
    SettingInfo{.path = "outputMpeY", .kind = SettingKind::Choice, .choices = kMpeYChoices, .extras = &kOnMidiExtras},
    boolean("collapseAftertouch", 0, &kOnMidiExtras),
    boolean("collapseMpe", 1, &kOnMidiExtras),
    integer("cv2Source", 0, 4, 0, {}, SettingUnits::None, &kCv2SourceExtras),
};
static_assert(plugin::conditions_are_valid(kInstrumentDeviceTable));
static_assert(plugin::mappings_are_valid(kInstrumentDeviceTable));
static_assert(plugin::conditions_are_valid(kTrackTable));
static_assert(plugin::mappings_are_valid(kTrackTable));

constexpr std::string_view kCcLabelPrefix = "ccLabels/";

/// The instrument-device table: the fixed rows, the hide flag, then one `ccLabels/<cc>` row per CC. The label paths are
/// built once, so the table's views stay valid for the program's life.
std::span<const SettingInfo> instrument_device_table() {
	static const std::vector<std::string> label_paths = [] {
		std::vector<std::string> paths;
		paths.reserve(kNumRealCcNumbers);
		for (int32_t cc = 0; cc < kNumRealCcNumbers; cc++) {
			paths.push_back(std::string{kCcLabelPrefix} + deluge::base::text::int_text(cc));
		}
		return paths;
	}();
	static const std::vector<SettingInfo> rows = [] {
		std::vector<SettingInfo> out(std::begin(kInstrumentDeviceTable), std::end(kInstrumentDeviceTable));
		out.push_back(boolean("hideUnlabeledCC", 0, &kOnMidiExtras));
		for (const std::string& path : label_paths) {
			out.push_back(text(path));
		}
		return out;
	}();
	return rows;
}

/// The CC a `ccLabels/<cc>` path names, or nullopt.
std::optional<uint8_t> cc_label_of(std::string_view path) {
	if (!path.starts_with(kCcLabelPrefix)) {
		return std::nullopt;
	}
	const std::optional<int64_t> cc = plugin::whole_number(path.substr(kCcLabelPrefix.size()));
	return cc && *cc >= 0 && *cc < kNumRealCcNumbers ? std::optional<uint8_t>{static_cast<uint8_t>(*cc)} : std::nullopt;
}

std::optional<Value> read_output(const DocOutput& o, SettingGroupId group, std::string_view path) {
	if (group == SettingGroupId::TRACK) {
		if (path == "bendRange") {
			return number(o.bend_range.value_or(kTrackBendRangeDefault));
		}
		if (path == "bendRangeMPE") {
			return number(o.bend_range_mpe.value_or(kTrackBendRangeMpeDefault));
		}
		if (path == "trackLink") {
			return number(o.track_link ? 1 : 0);
		}
		return path == "name" ? std::optional<Value>{Value::make_text(o.identity->name)} : std::nullopt;
	}
	if (path == "channel") {
		return number(o.device->channel);
	}
	if (path == "channelSuffix") {
		return number(o.device->channel_suffix);
	}
	if (path == "deviceDefinitionFileName") {
		return Value::make_text(o.device->device_definition_file_name);
	}
	if (path == "outputMpeY") {
		return number(o.device->output_mpe_y);
	}
	if (path == "collapseAftertouch") {
		return number(o.device->collapse_aftertouch ? 1 : 0);
	}
	if (path == "collapseMpe") {
		return number(o.device->collapse_mpe ? 1 : 0);
	}
	if (path == "cv2Source") {
		return number(std::to_underlying(o.device->cv2_source));
	}
	if (path == "hideUnlabeledCC") {
		return number(o.device->hide_unlabeled_cc ? 1 : 0);
	}
	if (const std::optional<uint8_t> cc = cc_label_of(path)) {
		const auto label = o.device->cc_labels.find(*cc);
		return Value::make_text(label != o.device->cc_labels.end() ? label->second : std::string{});
	}
	return std::nullopt;
}

void write_output(DocOutput& o, std::string_view path, const Value& value) {
	const std::string& text_value = value.str();
	const int32_t v = integer_of(value).value_or(0);
	if (path == "name") {
		o.identity.write().name = text_value;
	}
	else if (path == "trackLink") {
		o.track_link = v != 0;
	}
	else if (path == "bendRange") {
		o.bend_range = v;
	}
	else if (path == "bendRangeMPE") {
		o.bend_range_mpe = v;
	}
	else if (path == "channel") {
		o.device.write().channel = v;
	}
	else if (path == "channelSuffix") {
		o.device.write().channel_suffix = v;
	}
	else if (path == "deviceDefinitionFileName") {
		o.device.write().device_definition_file_name = text_value;
	}
	else if (path == "outputMpeY") {
		o.device.write().output_mpe_y = static_cast<uint8_t>(v);
	}
	else if (path == "collapseAftertouch") {
		o.device.write().collapse_aftertouch = v != 0;
	}
	else if (path == "collapseMpe") {
		o.device.write().collapse_mpe = v != 0;
	}
	else if (path == "cv2Source") {
		o.device.write().cv2_source = static_cast<CVMode>(v);
	}
	else if (path == "hideUnlabeledCC") {
		o.device.write().hide_unlabeled_cc = v != 0;
	}
	else if (const std::optional<uint8_t> cc = cc_label_of(path)) {
		if (text_value.empty()) {
			o.device.write().cc_labels.erase(*cc);
		}
		else {
			o.device.write().cc_labels[*cc] = text_value;
		}
	}
}

// ---------------------------------------------------------------------------------------------
// LANE (on DocDrum)

constexpr SettingInfo kLaneTable[] = {text("name")};

// SOUND_ROUTING (InstrumentSlot::routing on a synth track's DocOutput or a sound kit row's DocDrum)

/// The MIDI output channel as a file writes it: 0–15, or 255 for none. Nothing between is a channel.
constexpr std::array<std::string_view, 17> kMidiChannels{"0", "1",  "2",  "3",  "4",  "5",  "6",  "7",  "8",
                                                         "9", "10", "11", "12", "13", "14", "15", "255"};
/// The channel row's choice for none ("255").
constexpr int32_t kNoMidiChannel = 16;
static_assert(kMidiChannels[kNoMidiChannel] == "255" && SoundRouting::kNone == 255);
/// The MIDI output channel menu lists none first, then channels 1–16 (stored 0–15).
constexpr std::array<uint8_t, 17> kMidiChannelOrder{16, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
constexpr plugin::SettingDescriptorExtras kMidiChannelExtras{
    .mapping = {.kind = plugin::DisplayMappingKind::ChoiceOrder, .order = kMidiChannelOrder}};
/// The send and the note show on a kit lane alone.
constexpr std::array<int32_t, 1> kKitLaneOwner{std::to_underlying(plugin::SettingContext::Owner::KitLane)};
constexpr std::array kOnKitLane{plugin::owner_is(kKitLaneOwner)};
/// The sidechain send menu: fiftieths of the whole send, rounded to the nearest.
constexpr plugin::SettingDescriptorExtras kSendExtras{
    .mapping = plugin::DisplayMapping::of_kind(plugin::DisplayMappingKind::Fiftieths), .applies_when = kOnKitLane};
/// An unset note shows as the one a kit row plays at its own pitch.
constexpr int32_t kUnsetDrumNoteShownAs = 60;
constexpr plugin::SettingDescriptorExtras kNoteForDrumExtras{
    .mapping = {.kind = plugin::DisplayMappingKind::ClampHigh, .clamp_to = kUnsetDrumNoteShownAs},
    .applies_when = kOnKitLane};
constexpr SettingInfo kSoundRoutingTable[] = {
    SettingInfo{.path = "sideChainSend", .min = 0, .max = SoundRouting::kFullSend, .extras = &kSendExtras},
    SettingInfo{.path = "midiOutput/channel",
	            .kind = plugin::SettingKind::Choice,
	            .choices = kMidiChannels,
	            .default_value = kNoMidiChannel,
	            .extras = &kMidiChannelExtras},
    // An unset note (255, outside the row) reads as none: its menu shows kUnsetDrumNoteShownAs, and no menu value
    // stores it.
    SettingInfo{.path = "midiOutput/noteForDrum",
	            .min = 0,
	            .max = 127,
	            .user = {.user_min = 0, .user_max = 127, .stored_min = 0, .stored_max = 127},
	            .extras = &kNoteForDrumExtras},
};
static_assert(plugin::conditions_are_valid(kSoundRoutingTable));
static_assert(plugin::mappings_are_valid(kSoundRoutingTable));

/// The output record @p id of @p song: to read from a const song; to write in place from a mutable one (the write is
/// noted, and the pointer is good for that write alone).
const DocOutput* output_record(const Song& song, uint32_t id, Recorder /*by*/) {
	return song.output_structure.find(id);
}
DocOutput* output_record(Song& song, uint32_t id, Recorder by) {
	return song.output_structure.writable(id, by.sink<OutputRecords>(song));
}
/// @copydoc output_record
const DocDrum* drum_record(const Song& song, uint32_t id, Recorder /*by*/) {
	return song.drum_structure.find(id);
}
DocDrum* drum_record(Song& song, uint32_t id, Recorder by) {
	return song.drum_structure.writable(id, by.sink<DrumRecords>(song));
}

/// The routing record @p owner names: a synth track's or a sound kit row's, or nullptr where it has no instrument.
template <class SongT>
auto* routing_of(SongT& song, const SettingOwner& owner, Recorder by) {
	using Routing = decltype(&payload_of(output_record(song, 0, by)->instrument)->routing);
	if (const auto* track = std::get_if<TrackAddress>(&owner)) {
		auto* output = output_record(song, track->output_id, by);
		if (output == nullptr) {
			return static_cast<Routing>(nullptr);
		}
		auto& slot = payload_of(output->instrument);
		return slot.has_value() ? static_cast<Routing>(&slot->routing) : nullptr;
	}
	if (const auto* lane = std::get_if<LaneAddress>(&owner)) {
		auto* drum = drum_record(song, lane->drum_id, by);
		if (drum == nullptr) {
			return static_cast<Routing>(nullptr);
		}
		auto& slot = payload_of(drum->instrument);
		return slot.has_value() ? static_cast<Routing>(&slot->routing) : nullptr;
	}
	return static_cast<Routing>(nullptr);
}

std::optional<Value> read_routing(const SoundRouting& routing, std::string_view path) {
	if (path == "sideChainSend") {
		return number(routing.side_chain_send);
	}
	if (path == "midiOutput/channel") {
		return Value::make_text(deluge::base::text::int_text(routing.midi_channel.value_or(SoundRouting::kNone)));
	}
	if (path == "midiOutput/noteForDrum") {
		return number(routing.midi_note.value_or(SoundRouting::kNone));
	}
	return std::nullopt;
}

/// @p routing with @p path set to @p v; a path past the send and the channel is the note (callers check the row).
void write_routing(SoundRouting& routing, std::string_view path, int32_t v) {
	if (path == "sideChainSend") {
		routing.side_chain_send = v;
	}
	else if (path == "midiOutput/channel") {
		routing.midi_channel = v == SoundRouting::kNone ? std::nullopt : std::optional{static_cast<uint8_t>(v)};
	}
	else {
		routing.midi_note = v == SoundRouting::kNone ? std::nullopt : std::optional{static_cast<uint8_t>(v)};
	}
}

// ---------------------------------------------------------------------------------------------
// NOTE_ROW (on DocNoteRow)

constexpr std::span<const std::string_view> kDirectionChoices{schema::kSequenceDirectionWords};
/// A clip has no parent direction to obey: its menu lists the first three.
constexpr std::span<const std::string_view> kClipDirectionChoices = kDirectionChoices.first(3);
/// The factory bend ranges: a whole clip's, and a finger's (MPE).
constexpr int32_t kDefaultBendRange = 2;
constexpr int32_t kDefaultBendRangeMpe = 48;

/// A sound kit row's bend: the MIDI and gate rows' menus have none.
constexpr std::array<int32_t, 1> kSoundDrum{std::to_underlying(Instrument::SoundDrum)};
constexpr std::array kOnSoundDrum{plugin::instrument_is(kSoundDrum)};
constexpr plugin::SettingDescriptorExtras kOnSoundDrumExtras{.applies_when = kOnSoundDrum};

constexpr SettingInfo kNoteRowTable[] = {
    SettingInfo{.path = "sequenceDirection", .kind = SettingKind::Choice, .choices = kDirectionChoices},
    // A kit row's finger bend; a melodic row has none of its own.
    integer("bendRange", 0, kMaxBendRange, kDefaultBendRangeMpe, {}, SettingUnits::Semitones, &kOnSoundDrumExtras),
};
static_assert(plugin::conditions_are_valid(kNoteRowTable));
static_assert(plugin::mappings_are_valid(kNoteRowTable));
static_assert(plugin::conditions_are_valid(kLaneTable));
static_assert(plugin::mappings_are_valid(kLaneTable));

/// The note row @p address names in @p song (a Song or a const Song), or nullptr.
template <class SongT>
auto* resolve_note_row(SongT& song, const NoteRowAddress& address) {
	auto* clip = song.clip_structure.find(std::to_underlying(address.clip));
	using Row = std::remove_reference_t<decltype(clip->note_rows.front())>;
	return clip != nullptr ? clip->find_row(address.row) : static_cast<Row*>(nullptr);
}

// ---------------------------------------------------------------------------------------------
// AUDIO_INPUT (on DocOutput)

/// The track an input records from shows only while the input records a specific track.
constexpr std::array<int32_t, 1> kSpecificTrackChannel{kInputChannelSpecificTrack};
constexpr std::array kRecordsATrack{plugin::setting_is("inputChannel", kSpecificTrackChannel)};
constexpr plugin::SettingDescriptorExtras kRecordingFromExtras{.applies_when = kRecordsATrack};

constexpr SettingInfo kAudioInputTable[] = {
    SettingInfo{.path = "mode", .kind = SettingKind::Choice, .choices = kAudioModeWords},
    SettingInfo{.path = "inputChannel", .kind = SettingKind::Choice, .choices = kInputChannelWords, .default_value = 1},
    // Another track's durable id; -1 = none.
    integer("outputRecordingFrom", -1, base::numeric::kMaxOf<int32_t>, -1, {}, SettingUnits::None,
	        &kRecordingFromExtras),
};
static_assert(plugin::conditions_are_valid(kAudioInputTable));
static_assert(plugin::mappings_are_valid(kAudioInputTable));

std::optional<Value> read_audio_input(const DocOutput& o, std::string_view path) {
	if (path == "mode") {
		return Value::make_text(std::string{kAudioModeWords[o.audio->audio_mode]});
	}
	if (path == "inputChannel") {
		return Value::make_text(std::string{kInputChannelWords[o.audio->input_channel]});
	}
	return number(o.audio->recording_from_output_id ? int64_t{*o.audio->recording_from_output_id} : -1);
}

void write_audio_input(DocOutput& o, std::string_view path, const Value& value) {
	if (path == "mode") {
		o.audio.write().audio_mode = static_cast<uint8_t>(index_of_word(kAudioModeWords, value.str()).value_or(0));
	}
	else if (path == "inputChannel") {
		o.audio.write().input_channel = static_cast<int8_t>(index_of_word(kInputChannelWords, value.str()).value_or(0));
	}
	else {
		const int32_t v = integer_of(value).value_or(-1);
		o.audio.write().recording_from_output_id =
		    v < 0 ? std::nullopt : std::optional<uint32_t>{static_cast<uint32_t>(v)};
	}
}

// ---------------------------------------------------------------------------------------------
// CLIP and CLIP_VALUES (on DocClip)

constexpr SettingInfo kClipTable[] = {
    text("name"),
    SettingInfo{.path = "sequenceDirection",
	            .kind = SettingKind::Choice,
	            .choices = kClipDirectionChoices,
	            .extras = &kOnDirectedClipExtras},
};
static_assert(plugin::conditions_are_valid(kClipTable));
static_assert(plugin::mappings_are_valid(kClipTable));

constexpr SettingInfo kClipValuesTable[] = {
    integer("midiBank", 0, kNoMidiProgram, kNoMidiProgram, {}, SettingUnits::None, &kOnMidiExtras),
    integer("midiSub", 0, kNoMidiProgram, kNoMidiProgram, {}, SettingUnits::None, &kOnMidiExtras),
    integer("midiPGM", 0, kNoMidiProgram, kNoMidiProgram, {}, SettingUnits::None, &kOnMidiExtras),
    integer("bendRange", 0, kMaxBendRange, kDefaultBendRange, {}, SettingUnits::Semitones, &kOnMelodicTrackExtras),
    integer("bendRangeMPE", 0, kMaxBendRange, kDefaultBendRangeMpe, {}, SettingUnits::Semitones,
	        &kOnMelodicTrackExtras),
};
static_assert(plugin::conditions_are_valid(kClipValuesTable));
static_assert(plugin::mappings_are_valid(kClipValuesTable));

// ---------------------------------------------------------------------------------------------
// AUDIO_CLIP (on DocAudioClip)

/// The transpose menu: one value in cents over the semitones and the cents row.
constexpr plugin::SettingDescriptorExtras kTransposeExtras{
    .mapping = {.kind = plugin::DisplayMappingKind::TransposeCents, .partner = "cents"}};
/// The interpolation menu lists linear first: menu 0 stores 1.
constexpr plugin::SettingDescriptorExtras kInterpolationExtras{
    .mapping = plugin::DisplayMapping::of_kind(plugin::DisplayMappingKind::InvertedBool)};

constexpr SettingInfo kAudioClipTable[] = {
    // A row's range is int32: a marker past 2^31 frames (an 8-bit file over 2 GB) is refused, though the record holds
    // 64 bits.
    integer("startSamplePos", 0, base::numeric::kMaxOf<int32_t>),
    integer("endSamplePos", 0, base::numeric::kMaxOf<int32_t>),
    SettingInfo{.path = "transpose",
	            .kind = SettingKind::Integer,
	            .min = -96,
	            .max = 96,
	            .units = SettingUnits::Cents,
	            .extras = &kTransposeExtras},
    integer("cents", -50, 50, 0, {}, SettingUnits::Cents),
    SettingInfo{.path = "linearInterpolation", .kind = SettingKind::Bool, .extras = &kInterpolationExtras},
    boolean("pitchSpeedIndependent", 1),
    boolean("reversed"),
    integer("attack", base::numeric::kMinOf<int32_t>, base::numeric::kMaxOf<int32_t>, base::numeric::kMinOf<int32_t>,
	        {}, SettingUnits::None, &kStandardExtras),
    SettingInfo{.path = "priority",
	            .kind = SettingKind::Choice,
	            .choices = plugin::kVoicePriorityWords,
	            .default_value = std::to_underlying(plugin::VoicePriority::Medium)},
    boolean("overdubsShouldCloneAudioTrack", 1),
};
static_assert(plugin::conditions_are_valid(kAudioClipTable));
static_assert(plugin::mappings_are_valid(kAudioClipTable));

std::optional<Value> read_audio_clip(const DocAudioClip& c, std::string_view path) {
	if (path == "startSamplePos") {
		return number(static_cast<int64_t>(c.start_pos));
	}
	if (path == "endSamplePos") {
		return number(static_cast<int64_t>(c.end_pos));
	}
	if (path == "transpose") {
		return number(c.transpose);
	}
	if (path == "cents") {
		return number(c.cents);
	}
	if (path == "linearInterpolation") {
		return number(c.interpolation_mode == plugin::InterpolationMode::Linear ? 1 : 0);
	}
	if (path == "pitchSpeedIndependent") {
		return number(c.pitch_and_speed_independent ? 1 : 0);
	}
	if (path == "reversed") {
		return number(c.reversed ? 1 : 0);
	}
	if (path == "attack") {
		return number(c.attack);
	}
	if (path == "priority") {
		return number(std::to_underlying(c.voice_priority));
	}
	if (path == "overdubsShouldCloneAudioTrack") {
		return number(c.overdubs_should_clone ? 1 : 0);
	}
	return std::nullopt;
}

void write_audio_clip(DocAudioClip& c, std::string_view path, int32_t v) {
	if (path == "startSamplePos") {
		c.start_pos = static_cast<uint64_t>(v);
	}
	else if (path == "endSamplePos") {
		c.end_pos = static_cast<uint64_t>(v);
	}
	else if (path == "transpose") {
		c.transpose = static_cast<int16_t>(v);
	}
	else if (path == "cents") {
		c.cents = static_cast<int8_t>(v);
	}
	else if (path == "linearInterpolation") {
		c.interpolation_mode = v != 0 ? plugin::InterpolationMode::Linear : plugin::InterpolationMode::Smooth;
	}
	else if (path == "pitchSpeedIndependent") {
		c.pitch_and_speed_independent = v != 0;
	}
	else if (path == "reversed") {
		c.reversed = v != 0;
	}
	else if (path == "attack") {
		c.attack = v;
	}
	else if (path == "priority") {
		c.voice_priority = static_cast<plugin::VoicePriority>(v);
	}
	else if (path == "overdubsShouldCloneAudioTrack") {
		c.overdubs_should_clone = v != 0;
	}
}

// ---------------------------------------------------------------------------------------------
// CLIP_ARP (in DocClip's value layer) and LANE_ARP (on DocDrum)

bool is_arp_group(SettingGroupId group) {
	return group == SettingGroupId::CLIP_ARP || group == SettingGroupId::LANE_ARP;
}

/// @brief Notes the clip @p address names before a write of its fields (Song::note_clip_fields): a clip setting, a
///        clip value or a clip's arp. Other owners' records note themselves.
void note_clip_owner(const Song& song, const SettingAddress& address, Recorder by) {
	const bool clip_group = address.group == SettingGroupId::CLIP || address.group == SettingGroupId::CLIP_VALUES
	                        || address.group == SettingGroupId::CLIP_ARP;
	if (const auto* clip = std::get_if<ClipAddress>(&address.owner); clip_group && clip != nullptr) {
		song.note_clip_fields(ClipId{clip->clip_id}, by);
	}
}

/// The slot of the arp record @p address names (empty until one is recorded); nullptr when the owner does not resolve.
template <class SongT>
auto* arp_record_of(SongT& song, const SettingAddress& address, Recorder by) {
	if (address.group == SettingGroupId::CLIP_ARP) {
		const auto* clip = std::get_if<ClipAddress>(&address.owner);
		auto* record = clip != nullptr ? song.clip_structure.find(clip->clip_id) : nullptr;
		return record != nullptr ? &record->fields.values.arp : nullptr;
	}
	const auto* lane = std::get_if<LaneAddress>(&address.owner);
	auto* drum = lane != nullptr ? drum_record(song, lane->drum_id, by) : nullptr;
	return drum != nullptr ? &payload_of(drum->arp) : nullptr;
}

Value word(std::span<const std::string_view> words, size_t index) {
	return Value::make_text(std::string{index < words.size() ? words[index] : words.front()});
}

/// The arp record's key for the setting at @p path: the path's last part, for an arp path; empty for any other.
std::string_view arp_key(std::string_view path) {
	constexpr std::string_view kPrefix = "arpeggiator/";
	return path.starts_with(kPrefix) ? path.substr(kPrefix.size()) : std::string_view{};
}

std::optional<Value> read_arp(const ArpRecord& record, std::string_view path) {
	if (path == "arpeggiator/preset") {
		return word(plugin::kArpPresetWords, preset_of(record));
	}
	if (const plugin::SettingInfo* host = plugin::find_setting(plugin::kArpHostRows, path)) {
		return number(host_value(record, path).value_or(host->default_value));
	}
	const std::string_view key = arp_key(path);
	if (const bool* flag = serialization::schema::member_at<bool>(schema::kArpSchema, record, key)) {
		return number(*flag ? 1 : 0);
	}
	const uint8_t* field = serialization::schema::member_at<uint8_t>(schema::kArpSchema, record, key);
	if (field == nullptr) {
		return std::nullopt;
	}
	const SettingInfo* row = plugin::find_setting(plugin::kArpSettingRows, path);
	if (row->kind == SettingKind::Choice && path != "arpeggiator/syncType") {
		return word(row->choices, *field);
	}
	return number(*field);
}

void write_arp(ArpRecord& record, std::string_view path, const Value& value) {
	const SettingInfo* row = plugin::find_setting(plugin::kArpSettingRows, path);
	const auto index = [&] {
		return static_cast<uint8_t>(std::ranges::find(row->choices, value.str()) - row->choices.begin());
	};
	if (path == "arpeggiator/preset") {
		const std::optional<plugin::ArpPresetFields> fields = plugin::arp_preset_fields(index());
		record.mode = fields->mode;
		record.octave_mode = fields->octave_mode.value_or(record.octave_mode);
		record.note_mode = fields->note_mode.value_or(record.note_mode);
		return;
	}
	const int32_t v = integer_of(value).value_or(0);
	if (host_index(path)) {
		set_host_value(record, path, v);
	}
	else if (bool* flag = serialization::schema::member_at<bool>(schema::kArpSchema, record, arp_key(path))) {
		*flag = v != 0;
	}
	else if (uint8_t* field = serialization::schema::member_at<uint8_t>(schema::kArpSchema, record, arp_key(path))) {
		*field = row->kind == SettingKind::Choice && path != "arpeggiator/syncType" ? index() : static_cast<uint8_t>(v);
	}
}

} // namespace menu_tables
} // namespace

SettingRecordSnapshot snapshot_setting_record(Song& song, const SettingAddress& address, Recorder by) {
	if (address.group == SettingGroupId::SOUND_ROUTING) {
		const SoundRouting* routing = routing_of(song, address.owner, by);
		return routing != nullptr ? SettingRecordSnapshot{.routing = *routing} : SettingRecordSnapshot{};
	}
	if (!is_arp_group(address.group)) {
		return {};
	}
	const std::optional<ArpRecord>* record = arp_record_of(song, address, by);
	return record != nullptr ? SettingRecordSnapshot{.arp = *record} : SettingRecordSnapshot{};
}

bool restore_setting_record(Song& song, const SettingAddress& address, const SettingRecordSnapshot& snapshot,
                            Recorder by) {
	if (snapshot.routing && address.group == SettingGroupId::SOUND_ROUTING) {
		SoundRouting* routing = routing_of(song, address.owner, by);
		if (routing == nullptr) {
			return false;
		}
		*routing = *snapshot.routing;
		return true;
	}
	if (!snapshot.arp || !is_arp_group(address.group)) {
		return false;
	}
	std::optional<ArpRecord>* record = arp_record_of(song, address, by);
	if (record == nullptr) {
		return false;
	}
	note_clip_owner(song, address, by);
	*record = *snapshot.arp;
	return true;
}

bool is_derived_setting(SettingGroupId group, std::string_view path) {
	return is_arp_group(group) && path == "arpeggiator/preset";
}

std::optional<Value> arp_setting_value(const ArpRecord& record, std::string_view path) {
	return read_arp(record, path);
}

std::span<const SettingInfo> table_of(SettingGroupId group) {
	switch (group) {
	case SettingGroupId::SONG:
		return song_table();
	case SettingGroupId::TRACK:
		return kTrackTable;
	case SettingGroupId::INSTRUMENT_DEVICE:
		return instrument_device_table();
	case SettingGroupId::LANE:
		return kLaneTable;
	case SettingGroupId::NOTE_ROW:
		return kNoteRowTable;
	case SettingGroupId::AUDIO_CLIP:
		return kAudioClipTable;
	case SettingGroupId::CLIP:
		return kClipTable;
	case SettingGroupId::CLIP_VALUES:
		return kClipValuesTable;
	case SettingGroupId::AUDIO_INPUT:
		return kAudioInputTable;
	case SettingGroupId::CLIP_ARP:
	case SettingGroupId::LANE_ARP:
		return plugin::kArpRows;
	case SettingGroupId::SOUND_ROUTING:
		return kSoundRoutingTable;
	case SettingGroupId::DEVICE:
		return device_table();
	}
	return {};
}

std::optional<Value> read_setting(Song& song, const SettingAddress& address, std::string_view path) {
	return read_setting(std::as_const(song), address, path);
}

std::optional<Value> read_setting(const Song& song, const SettingAddress& address, std::string_view path) {
	if (plugin::find_setting(table_of(address.group), path) == nullptr) {
		return std::nullopt;
	}
	switch (address.group) {
	case SettingGroupId::SONG:
		return read_song(song, path);
	case SettingGroupId::TRACK:
	case SettingGroupId::INSTRUMENT_DEVICE: {
		const auto* track = std::get_if<TrackAddress>(&address.owner);
		const DocOutput* output = track != nullptr ? song.output_structure.find(track->output_id) : nullptr;
		return output != nullptr ? read_output(*output, address.group, path) : std::nullopt;
	}
	case SettingGroupId::AUDIO_INPUT: {
		const auto* track = std::get_if<TrackAddress>(&address.owner);
		const DocOutput* output = track != nullptr ? song.output_structure.find(track->output_id) : nullptr;
		return output != nullptr ? read_audio_input(*output, path) : std::nullopt;
	}
	case SettingGroupId::LANE: {
		const auto* lane = std::get_if<LaneAddress>(&address.owner);
		const DocDrum* drum = lane != nullptr ? song.drum_structure.find(lane->drum_id) : nullptr;
		return drum != nullptr ? std::optional<Value>{Value::make_text(drum->identity->name)} : std::nullopt;
	}
	case SettingGroupId::NOTE_ROW: {
		const auto* row_address = std::get_if<NoteRowAddress>(&address.owner);
		const DocNoteRow* row = row_address != nullptr ? resolve_note_row(song, *row_address) : nullptr;
		if (row == nullptr) {
			return std::nullopt;
		}
		if (path == "bendRange") {
			return number(row->bend_range.value_or(kDefaultBendRangeMpe));
		}
		return Value::make_text(std::string{to_string(row->sequence_direction)});
	}
	case SettingGroupId::AUDIO_CLIP: {
		const auto* clip = std::get_if<ClipAddress>(&address.owner);
		const DocAudioClip* record = clip != nullptr ? song.audio_clip_structure.find(clip->clip_id) : nullptr;
		return record != nullptr ? read_audio_clip(*record, path) : std::nullopt;
	}
	case SettingGroupId::CLIP:
	case SettingGroupId::CLIP_VALUES: {
		const auto* clip = std::get_if<ClipAddress>(&address.owner);
		const DocClip* record = clip != nullptr ? song.clip_structure.find(clip->clip_id) : nullptr;
		if (record == nullptr) {
			return std::nullopt;
		}
		if (address.group == SettingGroupId::CLIP_VALUES) {
			return number(
			    resolve(record->fields.values, path, plugin::find_setting(kClipValuesTable, path)->default_value));
		}
		if (path == "name") {
			return Value::make_text(record->fields.name);
		}
		return Value::make_text(std::string{to_string(record->fields.sequence_direction)});
	}
	case SettingGroupId::CLIP_ARP:
	case SettingGroupId::LANE_ARP: {
		const std::optional<ArpRecord>* record = arp_record_of(song, address, kUnrecorded);
		return record != nullptr ? read_arp(record->value_or(ArpRecord{}), path) : std::nullopt;
	}
	case SettingGroupId::SOUND_ROUTING: {
		const SoundRouting* routing = routing_of(song, address.owner, kUnrecorded);
		return routing != nullptr ? read_routing(*routing, path) : std::nullopt;
	}
	case SettingGroupId::DEVICE:
		return std::nullopt; // the device's own settings: no song holds them
	}
	return std::nullopt;
}

namespace {

/// The output record of the track @p address names, to write (noted first by @p by), or nullptr.
DocOutput* track_output(Song& song, const SettingAddress& address, Recorder by) {
	const auto* track = std::get_if<TrackAddress>(&address.owner);
	return track != nullptr ? song.output_structure.writable(track->output_id, by.sink<OutputRecords>(song)) : nullptr;
}

/// Writes @p value at @p path of the note row @p address names; false where none resolves or the value is refused.
bool write_note_row_setting(Song& song, const SettingAddress& address, std::string_view path, const Value& value,
                            int32_t v) {
	const auto* row_address = std::get_if<NoteRowAddress>(&address.owner);
	DocNoteRow* row = row_address != nullptr ? resolve_note_row(song, *row_address) : nullptr;
	if (row == nullptr) {
		return false;
	}
	if (path == "bendRange") {
		row->bend_range = v;
		return true;
	}
	const std::optional<SequenceDirection> direction = parse_sequence_direction(value.str());
	if (!direction) {
		return false;
	}
	row->sequence_direction = *direction;
	return true;
}

/// Writes @p value at @p path of the clip @p address names, its fields noted first by @p by; false where none
/// resolves or the value is refused.
bool write_clip_setting(Song& song, const SettingAddress& address, std::string_view path, const Value& value, int32_t v,
                        Recorder by) {
	const auto* clip = std::get_if<ClipAddress>(&address.owner);
	DocClipFields* record = clip != nullptr ? song.write_clip_fields(ClipId{clip->clip_id}, by) : nullptr;
	if (record == nullptr) {
		return false;
	}
	if (address.group == SettingGroupId::CLIP_VALUES) {
		*value_at(record->values, path) = v;
		return true;
	}
	if (path == "name") {
		record->name = value.str();
		return true;
	}
	const std::optional<SequenceDirection> direction = parse_sequence_direction(value.str());
	if (!direction) {
		return false;
	}
	record->sequence_direction = *direction;
	return true;
}

/// Writes @p value at @p path of the arp record @p address names, noted first by @p by; false where none resolves.
bool write_arp_setting(Song& song, const SettingAddress& address, std::string_view path, const Value& value,
                       Recorder by) {
	std::optional<ArpRecord>* record = arp_record_of(song, address, by);
	if (record == nullptr) {
		return false;
	}
	note_clip_owner(song, address, by);
	write_arp(record->has_value() ? **record : record->emplace(), path, value);
	return true;
}

} // namespace

bool write_setting(Song& song, const SettingAddress& address, std::string_view path, const Value& value, Recorder by) {
	const std::string* text_value = serialization::text_of(&value);
	if (text_value == nullptr || !plugin::check_setting_text(table_of(address.group), path, *text_value)) {
		return false;
	}
	const int32_t v = integer_of(value).value_or(0);
	switch (address.group) {
	case SettingGroupId::SONG:
		if (!std::holds_alternative<SongAddress>(address.owner)) {
			return false;
		}
		write_song(song, path, v, by);
		return true;
	case SettingGroupId::TRACK:
	case SettingGroupId::INSTRUMENT_DEVICE:
		if (DocOutput* output = track_output(song, address, by)) {
			write_output(*output, path, value);
			return true;
		}
		return false;
	case SettingGroupId::AUDIO_INPUT:
		if (DocOutput* output = track_output(song, address, by)) {
			write_audio_input(*output, path, value);
			return true;
		}
		return false;
	case SettingGroupId::LANE: {
		const auto* lane = std::get_if<LaneAddress>(&address.owner);
		DocDrum* drum =
		    lane != nullptr ? song.drum_structure.writable(lane->drum_id, by.sink<DrumRecords>(song)) : nullptr;
		if (drum == nullptr) {
			return false;
		}
		drum->identity.write().name = value.str();
		return true;
	}
	case SettingGroupId::NOTE_ROW:
		return write_note_row_setting(song, address, path, value, v);
	case SettingGroupId::AUDIO_CLIP: {
		const auto* clip = std::get_if<ClipAddress>(&address.owner);
		if (clip == nullptr || song.audio_clip_structure.find(clip->clip_id) == nullptr) {
			return false;
		}
		write_audio_clip(*song.audio_clip_structure.write(clip->clip_id, by.sink<AudioClipRecords>(song)), path, v);
		return true;
	}
	case SettingGroupId::CLIP:
	case SettingGroupId::CLIP_VALUES:
		return write_clip_setting(song, address, path, value, v, by);
	case SettingGroupId::CLIP_ARP:
	case SettingGroupId::LANE_ARP:
		return write_arp_setting(song, address, path, value, by);
	case SettingGroupId::SOUND_ROUTING: {
		SoundRouting* routing = routing_of(song, address.owner, by);
		return routing != nullptr && write_routing_setting(*routing, path, value);
	}
	case SettingGroupId::DEVICE:
		return false; // the device's own settings: no song holds them
	}
	return false;
}

namespace {

/// The slot of @p address's own value at @p path when it may be left to the track, or nullptr.
template <class SongT>
auto* own_slot(SongT& song, const SettingAddress& address, std::string_view path, Recorder by) {
	using Slot = decltype(&song.clip_structure.find(0)->fields.values.midi_bank);
	if (address.group == SettingGroupId::CLIP_VALUES) {
		const auto* clip = std::get_if<ClipAddress>(&address.owner);
		auto* record = clip != nullptr ? song.clip_structure.find(clip->clip_id) : nullptr;
		return record != nullptr ? static_cast<Slot>(value_at(record->fields.values, path)) : nullptr;
	}
	if (address.group == SettingGroupId::NOTE_ROW && path == "bendRange") {
		const auto* row_address = std::get_if<NoteRowAddress>(&address.owner);
		auto* row = row_address != nullptr ? resolve_note_row(song, *row_address) : nullptr;
		return row != nullptr ? static_cast<Slot>(&row->bend_range) : nullptr;
	}
	if (address.group == SettingGroupId::TRACK && (path == "bendRange" || path == "bendRangeMPE")) {
		const auto* track = std::get_if<TrackAddress>(&address.owner);
		auto* output = track != nullptr ? output_record(song, track->output_id, by) : nullptr;
		if (output == nullptr) {
			return static_cast<Slot>(nullptr);
		}
		return static_cast<Slot>(path == "bendRange" ? &output->bend_range : &output->bend_range_mpe);
	}
	return static_cast<Slot>(nullptr);
}

/// The arp record whose host value at @p path @p address names, or nullptr.
template <class SongT>
auto* arp_host_owner(SongT& song, const SettingAddress& address, std::string_view path, Recorder by) {
	auto* record = arp_record_of(song, address, by);
	using Record = decltype(&**record);
	if (!is_arp_group(address.group) || !host_index(path)) {
		return static_cast<Record>(nullptr);
	}
	return record != nullptr && record->has_value() ? &**record : static_cast<Record>(nullptr);
}

bool leavable(const SettingAddress& address, std::string_view path) {
	return address.group == SettingGroupId::CLIP_VALUES
	       || (address.group == SettingGroupId::NOTE_ROW && path == "bendRange")
	       || (address.group == SettingGroupId::TRACK && (path == "bendRange" || path == "bendRangeMPE"))
	       || (is_arp_group(address.group) && plugin::find_setting(plugin::kArpHostRows, path) != nullptr);
}

} // namespace

bool holds_setting(Song& song, const SettingAddress& address, std::string_view path) {
	return holds_setting(std::as_const(song), address, path);
}

bool holds_setting(const Song& song, const SettingAddress& address, std::string_view path) {
	if (!leavable(address, path)) {
		return read_setting(song, address, path).has_value();
	}
	if (is_arp_group(address.group)) {
		const ArpRecord* record = arp_host_owner(song, address, path, kUnrecorded);
		return record != nullptr && host_value(*record, path).has_value();
	}
	const std::optional<int32_t>* slot = own_slot(song, address, path, kUnrecorded);
	return slot != nullptr && slot->has_value();
}

void forget_setting(Song& song, const SettingAddress& address, std::string_view path, Recorder by) {
	note_clip_owner(song, address, by);
	if (ArpRecord* record = arp_host_owner(song, address, path, by)) {
		set_host_value(*record, path, std::nullopt);
	}
	else if (std::optional<int32_t>* slot = own_slot(song, address, path, by)) {
		slot->reset();
	}
}

const SoundRouting* sound_routing(const Song& song, const SettingOwner& owner) {
	return routing_of(song, owner, kUnrecorded);
}

SoundRouting* sound_routing(Song& song, const SettingOwner& owner, Recorder by) {
	return routing_of(song, owner, by);
}

std::optional<Value> read_routing_setting(const SoundRouting& routing, std::string_view path) {
	return plugin::find_setting(kSoundRoutingTable, path) != nullptr ? read_routing(routing, path) : std::nullopt;
}

bool write_routing_setting(SoundRouting& routing, std::string_view path, const Value& value) {
	const std::string* text_value = serialization::text_of(&value);
	if (text_value == nullptr || !plugin::check_setting_text(kSoundRoutingTable, path, *text_value)) {
		return false;
	}
	write_routing(routing, path, integer_of(value).value_or(0));
	return true;
}

} // namespace deluge::project

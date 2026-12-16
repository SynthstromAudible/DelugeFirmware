#pragma once

/// @file
/// @brief The schemas of the song's transport, groove, scale and reverb, and the codecs of a key, a note set and a
///        set of scales.

#include "music/key.h"
#include "music/pitch_class_set.h"
#include "music/scales.h"
#include "plugin/types/sync.h"
#include "project/groove.h"
#include "project/reverb_settings.h"
#include "project/scale_settings.h"
#include "project/schema/row_fields.h"
#include "project/song_codec.h"
#include "project/transport.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/value.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace deluge::project::schema {
namespace settings_detail {

/// Writes @p value, a tree of maps, lists and scalars, through @p out.
inline void write_tree(const serialization::Value& value, sch::Writer& out) {
	if (value.isMap()) {
		out.begin_record();
		for (const auto& [name, member] : value.entries()) {
			out.key(name);
			write_tree(member, out);
		}
		out.end_record();
	}
	else if (value.isArray()) {
		out.begin_list();
		for (const serialization::Value& item : value.items()) {
			write_tree(item, out);
		}
		out.end_list();
	}
	else if (int64_t number = 0;
	         value.scalarKind() == serialization::ScalarKind::NUMBER
	         && std::from_chars(value.str().data(), value.str().data() + value.str().size(), number).ec
	                == std::errc{}) {
		out.integer(number);
	}
	else {
		out.text(value.str());
	}
}

inline void write_key(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	write_tree(encode_key(*static_cast<const music::Key*>(member)), out);
}
inline std::expected<void, sch::LoadError::Kind> read_key(void* member, const sch::ScalarRule& /*rule*/,
                                                          sch::Reader& in, sch::WalkContext& /*context*/) {
	if (in.peek() != sch::Token::RECORD) {
		(void)in.value();
		return std::unexpected(sch::LoadError::Kind::WRONG_TYPE);
	}
	*static_cast<music::Key*>(member) = decode_key(in.value());
	return {};
}

inline void write_pitch_classes(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	write_tree(encode_pitch_classes(*static_cast<const music::PitchClassSet*>(member)), out);
}
inline std::expected<void, sch::LoadError::Kind> read_pitch_classes(void* member, const sch::ScalarRule& /*rule*/,
                                                                    sch::Reader& in, sch::WalkContext& /*context*/) {
	if (in.peek() != sch::Token::LIST) {
		(void)in.value();
		return std::unexpected(sch::LoadError::Kind::WRONG_TYPE);
	}
	*static_cast<music::PitchClassSet*>(member) = decode_pitch_classes(in.value());
	return {};
}

inline void write_scale_ids(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	write_tree(encode_scale_ids(*static_cast<const music::ScaleSet*>(member), music::built_in_scales()), out);
}
inline std::expected<void, sch::LoadError::Kind> read_scale_ids(void* member, const sch::ScalarRule& /*rule*/,
                                                                sch::Reader& in, sch::WalkContext& /*context*/) {
	if (in.peek() != sch::Token::LIST) {
		(void)in.value();
		return std::unexpected(sch::LoadError::Kind::WRONG_TYPE);
	}
	*static_cast<music::ScaleSet*>(member) = decode_scale_ids(in.value(), music::built_in_scales());
	return {};
}

} // namespace settings_detail

/// @brief A key as {`tuning`, `root`, `mode`: [pitch classes]}; another tuning reads as the new-song key.
inline constexpr sch::ScalarCodec kKeyCodec{
    .form = "key", .write = &settings_detail::write_key, .read = &settings_detail::read_key};
/// @brief A note set as a list of its pitch classes, ascending.
inline constexpr sch::ScalarCodec kPitchClassesCodec{.form = "pitchClasses",
                                                     .write = &settings_detail::write_pitch_classes,
                                                     .read = &settings_detail::read_pitch_classes};
/// @brief A set of the built-in scales as a list of their ids; an id no built-in scale has is ignored.
inline constexpr sch::ScalarCodec kScaleIdsCodec{
    .form = "scaleIds", .write = &settings_detail::write_scale_ids, .read = &settings_detail::read_scale_ids};

inline constexpr std::array<std::string_view, 3> kReverbModelWords{"freeverb", "mutable", "digital"};
static_assert(kReverbModelWords.size() == std::to_underlying(ReverbModel::DIGITAL) + 1);

namespace settings_detail {

inline constexpr sch::ScalarRule kSyncLevels{.min = 0, .max = plugin::kMaxSyncLevel};
inline constexpr sch::FieldDesc kClipId = sch::value_scalar<uint32_t>();

inline constexpr std::array kTransportFields{
    sch::scalar<&Transport::samples_per_timer_tick_big>("samplesPerTimerTick"),
    sch::scalar<&Transport::inside_world_tick_magnitude>("insideWorldTickMagnitude"),
    sch::scalar<&Transport::inside_world_tick_magnitude_offset_from_bpm>("insideWorldTickMagnitudeOffsetFromBpm"),
    sch::optional<&Transport::sync_scaling_clip_id>("syncScalingClip", kClipId),
};

inline constexpr std::array kGrooveFields{
    sch::scalar<&Groove::swing_amount>("swingAmount", {.min = -49, .max = 49}),
    sch::scalar<&Groove::swing_interval>("swingInterval", kSyncLevels),
};

inline constexpr std::array kScaleFields{
    sch::scalar_with<&ScaleSettings::key>("key", kKeyCodec, {}),
    sch::scalar_with<&ScaleSettings::user_scale_notes>("user", kPitchClassesCodec, {}),
    sch::scalar_with<&ScaleSettings::disabled_scales>("disabled", kScaleIdsCodec, {}),
};

inline constexpr std::array kReverbFields{
    sch::scalar<&ReverbSettings::room_size>("roomSize"),
    sch::scalar<&ReverbSettings::hpf>("hpf"),
    sch::scalar<&ReverbSettings::lpf>("lpf"),
    sch::scalar<&ReverbSettings::damping>("damping"),
    sch::scalar<&ReverbSettings::width>("width"),
    sch::scalar<&ReverbSettings::pan>("pan"),
    sch::scalar<&ReverbSettings::sidechain_volume>("sidechainVolume"),
    sch::scalar<&ReverbSettings::sidechain_shape>("sidechainShape"),
    sch::scalar<&ReverbSettings::sidechain_attack>("sidechainAttack"),
    sch::scalar<&ReverbSettings::sidechain_release>("sidechainRelease"),
    sch::scalar<&ReverbSettings::sidechain_sync>("sidechainSync", kSyncLevels),
    sch::scalar<&ReverbSettings::model>("model", {.words = kReverbModelWords}),
};

static_assert(sch::keys_unique(kTransportFields) && sch::keys_unique(kGrooveFields) && sch::keys_unique(kScaleFields)
              && sch::keys_unique(kReverbFields));

} // namespace settings_detail

inline constexpr sch::RecordDesc kTransportDesc =
    sch::open_record<&Transport::extras>("transport", settings_detail::kTransportFields);
inline constexpr sch::Schema<Transport> kTransportSchema{&kTransportDesc};
inline constexpr sch::RecordDesc kGrooveDesc =
    sch::open_record<&Groove::extras>("groove", settings_detail::kGrooveFields);
inline constexpr sch::Schema<Groove> kGrooveSchema{&kGrooveDesc};
inline constexpr sch::RecordDesc kScaleDesc =
    sch::open_record<&ScaleSettings::extras>("scale", settings_detail::kScaleFields);
inline constexpr sch::Schema<ScaleSettings> kScaleSchema{&kScaleDesc};
inline constexpr sch::RecordDesc kReverbDesc =
    sch::open_record<&ReverbSettings::extras>("reverb", settings_detail::kReverbFields);
inline constexpr sch::Schema<ReverbSettings> kReverbSchema{&kReverbDesc};

} // namespace deluge::project::schema

#pragma once

/// @file
/// @brief The mapping table's schema: every learned binding, its source command, its target as a record of its kind,
/// and whether it moves its target relatively.

#include "project/arrangement.h"
#include "project/controller_mapping.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "project/schema/param_target_schema.h"
#include "serialization/schema/containers.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/function_ref.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

namespace deluge::project::schema {

namespace sch = deluge::serialization::schema;

inline constexpr std::array<std::string_view, 3> kControlsOwnerWords{"output", "drum", "song"};
static_assert(kControlsOwnerWords.size() == std::to_underlying(ControlsAddress::Kind::SONG) + 1);

namespace mapping_detail {

/// Writes a USB id as hex text, as lsusb shows it: "0x1c75".
inline void write_usb_id(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	const uint16_t id = *static_cast<const uint16_t*>(member);
	std::array<char, 4> digits{};
	const std::to_chars_result result = std::to_chars(digits.data(), digits.data() + digits.size(), id, 16);
	const auto written = static_cast<size_t>(result.ptr - digits.data());
	std::string text{"0x"};
	text.append(digits.size() - written, '0'); // four digits, as lsusb shows them
	text.append(digits.data(), written);
	out.text(text);
}

/// Reads a USB id from hex text, "0x" then one to four hex digits in either case.
inline std::expected<void, sch::LoadError::Kind> read_usb_id(void* member, const sch::ScalarRule& /*rule*/,
                                                             sch::Reader& in, sch::WalkContext& /*context*/) {
	const std::optional<std::string> text = in.text();
	if (!text || text->size() < 3 || text->size() > 6 || (*text)[0] != '0'
	    || ((*text)[1] != 'x' && (*text)[1] != 'X')) {
		return std::unexpected(sch::LoadError::Kind::WRONG_TYPE);
	}
	uint16_t id = 0;
	const char* const end = text->data() + text->size();
	const auto [stop, error] = std::from_chars(text->data() + 2, end, id, 16);
	if (error != std::errc{} || stop != end) {
		return std::unexpected(sch::LoadError::Kind::WRONG_TYPE);
	}
	*static_cast<uint16_t*>(member) = id;
	return {};
}

/// A USB vendor or product id.
inline constexpr sch::ScalarCodec kUsbIdCodec{.form = "usbId", .write = &write_usb_id, .read = &read_usb_id};

/// A downstream USB device's port, numbered from 1.
inline constexpr sch::FieldDesc kDownstreamPort =
    sch::value_scalar<uint8_t>({.min = 1, .max = kMaxHostPort, .words = {}});

inline constexpr std::array<sch::FieldDesc, 0> kDinFields{};
inline constexpr std::array kUsbUpstreamFields{
    sch::scalar<&MidiUsbUpstream::port>("port", {.min = 1, .max = kNumUpstreamPorts, .words = {}}),
};
inline constexpr std::array kUsbDownstreamFields{
    sch::scalar<&MidiUsbDownstream::name>("name"),
    sch::scalar_with<&MidiUsbDownstream::vendor_id>("vendorId", kUsbIdCodec, {}),
    sch::scalar_with<&MidiUsbDownstream::product_id>("productId", kUsbIdCodec, {}),
    sch::optional<&MidiUsbDownstream::port>("port", kDownstreamPort),
};

inline constexpr sch::RecordDesc kDinDesc = sch::closed_record("midiDin", kDinFields);
inline constexpr sch::RecordDesc kUsbUpstreamDesc = sch::closed_record("midiUsbUpstream", kUsbUpstreamFields);
inline constexpr sch::RecordDesc kUsbDownstreamDesc = sch::closed_record("midiUsbDownstream", kUsbDownstreamFields);

/// One per alternative of MidiDeviceRef, in its order.
inline constexpr std::array kDeviceAlternatives{
    sch::Alternative{.word = "din", .record = &kDinDesc},
    sch::Alternative{.word = "usbUpstream", .record = &kUsbUpstreamDesc},
    sch::Alternative{.word = "usbDownstream", .record = &kUsbDownstreamDesc},
};
static_assert(kDeviceAlternatives.size() == std::variant_size_v<MidiDeviceRef>);

} // namespace mapping_detail

/// @brief A MIDI device reference: its kind first, then that kind's fields.
inline constexpr sch::VariantDesc kMidiDeviceKinds =
    sch::variant_of<MidiDeviceRef>(mapping_detail::kDeviceAlternatives);

namespace mapping_detail {

inline constexpr sch::FieldDesc kDevice = sch::value_variant(kMidiDeviceKinds);

inline constexpr std::array kCommandFields{
    sch::scalar<&MidiCommand::channel_or_zone>("channelOrZone"),
    sch::scalar<&MidiCommand::note_or_cc>("noteOrCc"),
    sch::optional<&MidiCommand::device>("device", kDevice),
};

using P = OwnerParamTarget;
inline constexpr std::array kParamFields{
    sch::scalar_at<P, P, [](auto& t) -> auto& { return t.owner.kind; }>("ownerKind", {.words = kControlsOwnerWords}),
    sch::scalar_at<P, P, [](auto& t) -> auto& { return t.owner.id; }>("ownerId"),
    sch::record<&OwnerParamTarget::param>("param", kParamTargetDesc),
};
inline constexpr std::array kClipMuteFields{sch::scalar<&ClipMuteTarget::clip_id>("clip")};
inline constexpr std::array kDrumMuteFields{sch::scalar<&DrumMuteTarget::drum_id>("drum")};
inline constexpr std::array kSectionLaunchFields{
    sch::scalar<&SectionLaunchTarget::section>("section", {.min = 0, .max = kMaxNumSections - 1})};
inline constexpr std::array kTrackInputFields{sch::scalar<&TrackInputTarget::output_id>("output")};
inline constexpr std::array kLaneInputFields{sch::scalar<&LaneInputTarget::drum_id>("drum")};

} // namespace mapping_detail

inline constexpr sch::RecordDesc kMidiCommandDesc = sch::closed_record("midiCommand", mapping_detail::kCommandFields);

namespace mapping_detail {

inline constexpr sch::RecordDesc kParamDesc = sch::closed_record("ownerParamTarget", kParamFields);
inline constexpr sch::RecordDesc kClipMuteDesc = sch::closed_record("clipMuteTarget", kClipMuteFields);
inline constexpr sch::RecordDesc kDrumMuteDesc = sch::closed_record("drumMuteTarget", kDrumMuteFields);
inline constexpr sch::RecordDesc kSectionLaunchDesc = sch::closed_record("sectionLaunchTarget", kSectionLaunchFields);
inline constexpr sch::RecordDesc kTrackInputDesc = sch::closed_record("trackInputTarget", kTrackInputFields);
inline constexpr sch::RecordDesc kLaneInputDesc = sch::closed_record("laneInputTarget", kLaneInputFields);

/// One per alternative of MappingTarget, in its order.
inline constexpr std::array kTargetAlternatives{
    sch::Alternative{"param", &kParamDesc},           sch::Alternative{"clipMute", &kClipMuteDesc},
    sch::Alternative{"drumMute", &kDrumMuteDesc},     sch::Alternative{"sectionLaunch", &kSectionLaunchDesc},
    sch::Alternative{"trackInput", &kTrackInputDesc}, sch::Alternative{"laneInput", &kLaneInputDesc},
};
static_assert(kTargetAlternatives.size() == std::variant_size_v<MappingTarget>);

} // namespace mapping_detail

inline constexpr sch::VariantDesc kMappingTargetKinds =
    sch::variant_of<MappingTarget>(mapping_detail::kTargetAlternatives);

namespace mapping_detail {

inline constexpr std::array kMappingFields{
    sch::record<&Mapping::source>("source", kMidiCommandDesc),
    sch::variant<&Mapping::target>("target", kMappingTargetKinds),
    sch::scalar<&Mapping::relative>("relative"),
};

} // namespace mapping_detail

inline constexpr sch::RecordDesc kMappingDesc =
    sch::open_record<&Mapping::extras>("mapping", mapping_detail::kMappingFields);

namespace mapping_detail {

inline void for_each_mapping(const void* list, sch::FunctionRef<void(const void*)> visit) {
	for (const Mapping& mapping : static_cast<const MappingTable*>(list)->entries()) {
		visit(&mapping);
	}
}
inline void clear_mappings(void* list) {
	*static_cast<MappingTable*>(list) = MappingTable{};
}
inline sch::Appended append_mapping(void* list, std::size_t /*index*/, std::size_t /*kind*/,
                                    sch::FunctionRef<void(void*)> fill) {
	Mapping mapping;
	fill(&mapping);
	static_cast<MappingTable*>(list)->restore(std::move(mapping));
	return sch::Appended::YES;
}

} // namespace mapping_detail

/// @brief The list ops of a mapping table: each mapping read back is restored as written.
inline constexpr sch::ListOps kMappingListOps{&mapping_detail::for_each_mapping, &mapping_detail::clear_mappings,
                                              &mapping_detail::append_mapping};
/// @brief A mapping table's item.
inline constexpr sch::FieldDesc kMappingItem = sch::value_record(kMappingDesc);

/// @brief A document's mapping table, under "mappings": a mapping naming a kind this firmware lacks (a newer
///        firmware's device or target) is dropped with a note, and the rest loads.
/// @tparam Member A pointer to the document's MappingTable.
/// @return The field.
template <auto Member>
[[nodiscard]] consteval sch::FieldDesc mapping_list() {
	return sch::skipping_unknown_kinds(
	    sch::list_with("mappings", sch::kMemberAccess<Member>, kMappingListOps, kMappingItem));
}

} // namespace deluge::project::schema

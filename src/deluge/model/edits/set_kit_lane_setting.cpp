#include "model/edits/set_kit_lane_setting.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/set_setting.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/setting_projection.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "plugin/types/setting.h"
#include "processing/sound/sound_drum.h"
#include "project/setting_group.h"
#include <cstdint>
#include <optional>
#include <string_view>

namespace deluge::edits {

namespace {

/// The context a lane's arp row is shown in: a KIT_LANE played by @p drum.
plugin::SettingContext laneContext(const ::Drum& drum) {
	using Instrument = plugin::SettingContext::Instrument;
	return {.owner = plugin::SettingContext::Owner::KitLane,
	        .instrument = drum.type == DrumType::MIDI   ? Instrument::MidiDrum
	                      : drum.type == DrumType::GATE ? Instrument::GateDrum
	                                                    : Instrument::SoundDrum};
}

/// Reads a lane's arp record for the row conditions.
struct LaneReader {
	const project::Song* model;
	project::SettingAddress address;

	[[nodiscard]] std::optional<int32_t> read(std::string_view path) const {
		const plugin::SettingInfo* row = plugin::find_setting(project::table_of(address.group), path);
		const auto value = row != nullptr ? project::read_setting(*model, address, path) : std::nullopt;
		return value ? plugin::stored_value(*row, value->str()) : std::nullopt;
	}
	[[nodiscard]] plugin::SettingReader reader() const {
		return {.read = [](const void* self,
		                   std::string_view path) { return static_cast<const LaneReader*>(self)->read(path); },
		        .self = this};
	}
};

/// Whether @p drum of @p kit can hold note tails, as its row in the kit's clip plays it (bridge::lane_clip): a kit
/// row's inclusion in the kit's arp needs them. Not a sound, or a sound with no params to read, it can.
bool allowsNoteTails(::Song& song, ::Kit& kit, ::Drum& drum) {
	if (drum.type != DrumType::SOUND || !drum.lane()) {
		return true;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* stack =
	    deluge::bridge::drum_stack_at(memory, song, kit, deluge::bridge::lane_clip(song, kit), *drum.lane());
	if (stack == nullptr || stack->paramManager == nullptr) {
		return true;
	}
	return static_cast<SoundDrum&>(drum).allowNoteTails(stack->addSoundFlags(), /*disregardSampleLoop=*/true);
}

} // namespace

Error SetKitLaneSetting::apply(Context& ctx) {
	drums_written_ = 0;
	::Kit* kit = deluge::bridge::kitAt(ctx.song, kit_id_);
	const plugin::SettingInfo* row = plugin::find_setting(project::table_of(project::SettingGroupId::LANE_ARP), path_);
	if (kit == nullptr || row == nullptr) {
		return Error::UNSPECIFIED;
	}
	for (::Drum* drum : kit->drums()) {
		if (!drum->id() || drum->doc() == nullptr) {
			continue;
		}
		const project::SettingAddress address{project::SettingGroupId::LANE_ARP,
		                                      project::LaneAddress{kit_id_, *drum->id()}};
		const LaneReader reader{&ctx.model, address};
		if (!plugin::setting_applies(*row, laneContext(*drum), reader.reader())
		    || (needs_note_tails_ && !allowsNoteTails(ctx.song, *kit, *drum))) {
			continue;
		}
		deluge::bridge::seedArpRecordAt(ctx.song, address);
		SetSetting write{address, path_, value_};
		if (write.apply(ctx) == Error::NONE) {
			drums_written_++;
		}
	}
	return Error::NONE;
}

} // namespace deluge::edits

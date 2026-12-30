// A model target's write through the app's sink reaches the record its menu's root names: the song's, a track's
// device, a clip's values, an audio clip's, a kit row's note row, a clip's arp or a kit lane's; and the root fills the
// addresses and the instrument the target resolves against. The host's facts answer as the engine does.

#include "definitions_cxx.hpp"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/shell_host/host_ports.h"
#include "model/topology/track_plays.h"
#include "modulation/params/param.h"
#include "project/lane_write_scope.h"
#include "ui/scenes/bind/ports/sound_facts.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"

#include "model/clip/instrument_clip.h"
#include "model/drum/midi_drum.h"
#include "model/edits/edit.h"
#include "model/edits/set_setting.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_set.h"
#include "plugin/types/setting.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/setting_group.h"
#include "storage/flash_storage.h"

#include "support/song_fixture.h"

#include "support/menu_context.h"

#include <array>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

#include "cppspec.hpp"

import deluge.serialization.value;

using namespace deluge::ui::scenes;
using deluge::plugin::SettingContext;
using deluge::project::SettingAddress;
using deluge::project::SettingGroupId;
using deluge::serialization::Value;
using deluge::ui::scenes::bind::Target;
using deluge::ui::scenes::menu::MenuContext;

namespace {

/// Reaches an output's active clip, which a kit row's stack is built on.
struct OutputPeek : ::Output {
	static Clip*& active_clip(Output& output) { return output.*(&OutputPeek::activeClip); }
};

Target model(SettingGroupId group, std::string_view path) {
	return {.kind = Target::Kind::MODEL, .path = path, .group = group};
}

/// Writes menu value @p menu of @p group's row @p path through the app's sink at @p ctx's addresses.
void write(const MenuContext& ctx, SettingGroupId group, std::string_view path, int32_t menu) {
	deluge::gui::shell_host::host_ports().writes->write(
	    {.target = model(group, path), .where = ctx.addresses, .menu_value = menu});
}

/// The record's value at @p path, as text, or "none".
std::string recorded(Song& song, const SettingAddress& address, std::string_view path) {
	const auto value = deluge::project::read_setting(song.project, address, path);
	return value ? value->str() : "none";
}

/// The text the row stores for menu value @p menu.
std::string stored_text(SettingGroupId group, std::string_view path, int32_t menu) {
	const auto& row = *deluge::plugin::find_setting(deluge::project::table_of(group), path);
	const auto stored = deluge::plugin::from_menu(row, menu);
	std::array<char, 16> scratch{};
	if (row.kind == deluge::plugin::SettingKind::Choice) {
		return std::string{deluge::plugin::stored_text(row, stored->first, scratch).value_or("?")};
	}
	return std::to_string(stored->first);
}

MenuContext song_root(Song& song) {
	return spec::ctx_of(song, deluge::gui::menuViewOf(nullptr), 0, false, true, true, false);
}

MenuContext clip_root(Song& song, Clip* clip) {
	return spec::ctx_of(song, deluge::gui::menuViewOf(clip), 0, false, false, false, false);
}

} // namespace

// clang-format off
describe model_targets("a model target's write reaches the record its menu names", ${
	it("fills a synth clip's addresses and what plays it", _ {
		spec::SongFixture f = spec::make_synth_song();
		const MenuContext ctx = clip_root(*f.song, f.clip);
		expect(ctx.addresses.clip.has_value()).to_be_true();
		if (ctx.addresses.clip.has_value()) {
			expect(ctx.addresses.clip->clip_id).to_equal(f.clip->id());
		}
		expect(ctx.addresses.track.has_value()).to_be_true();
		if (ctx.addresses.track.has_value()) {
			expect(ctx.addresses.track->output_id).to_equal(*f.instrument->id());
		}
		expect(ctx.addresses.instrument).to_equal(SettingContext::Instrument::Synth);
		expect(ctx.addresses.lane.has_value()).to_be_false();
	});

	it("fills a kit row's lane and note row", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* drum = spec::add_drum<SoundDrum>(f);
		const MenuContext ctx = clip_root(*f.song, f.clip);
		expect(ctx.addresses.lane.has_value()).to_be_true();
		if (ctx.addresses.lane.has_value()) {
			expect(ctx.addresses.lane->drum_id).to_equal(*drum->id());
			expect(ctx.addresses.lane->kit_id).to_equal(*f.instrument->id());
		}
		expect(ctx.addresses.note_row)
		    .to_equal(deluge::bridge::address_of(*f.clip, *f.clip->getNoteRowForDrum(drum)));
		expect(ctx.addresses.instrument).to_equal(SettingContext::Instrument::Kit);
	});

	it("writes the song's reverb, and the reverb re-reads it", _ {
		spec::SongFixture f = spec::make_synth_song();
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = false;
		write(song_root(*f.song), SettingGroupId::SONG, "reverb/roomSize", 25);
		expect(recorded(*f.song, {SettingGroupId::SONG, deluge::project::SongAddress{}}, "reverb/roomSize"))
		    .to_equal(stored_text(SettingGroupId::SONG, "reverb/roomSize", 25));
		expect(AudioEngine::mustUpdateReverbParamsBeforeNextRender.load()).to_be_true();
	});

	it("writes a CV track's second source onto the record and the instrument", _ {
		spec::SongFixture f = spec::make_cv_song();
		const MenuContext ctx = clip_root(*f.song, f.clip);
		write(ctx, SettingGroupId::INSTRUMENT_DEVICE, "cv2Source", 2);
		const std::string text = stored_text(SettingGroupId::INSTRUMENT_DEVICE, "cv2Source", 2);
		expect(recorded(*f.song, {SettingGroupId::INSTRUMENT_DEVICE, *ctx.addresses.track}, "cv2Source")).to_equal(text);
		expect(std::to_string(static_cast<int>(static_cast<CVInstrument*>(f.instrument)->getCV2Mode()))).to_equal(text);
	});

	it("writes a MIDI clip's program", _ {
		spec::SongFixture f = spec::make_midi_song();
		const MenuContext ctx = clip_root(*f.song, f.clip);
		write(ctx, SettingGroupId::CLIP_VALUES, "midiPGM", 17);
		expect(recorded(*f.song, {SettingGroupId::CLIP_VALUES, *ctx.addresses.clip}, "midiPGM")).to_equal("17");
	});

	it("writes an audio clip's reverse", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		const MenuContext ctx = clip_root(*f.song, f.clip);
		expect(ctx.addresses.instrument).to_equal(SettingContext::Instrument::Audio);
		write(ctx, SettingGroupId::AUDIO_CLIP, "reversed", 1);
		expect(recorded(*f.song, {SettingGroupId::AUDIO_CLIP, *ctx.addresses.clip}, "reversed")).to_equal("1");
		expect(f.clip->sampleControls.reversed).to_be_true();
	});

	it("writes a sound setting an audio clip also has onto the audio clip's own row", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		const MenuContext ctx = clip_root(*f.song, f.clip);
		const Target priority{.kind = Target::Kind::SOUND, .path = "voicePriority", .audio_clip_path = "priority"};
		deluge::gui::shell_host::host_ports().writes->write({.target = priority, .where = ctx.addresses, .menu_value = 2});
		expect(recorded(*f.song, {SettingGroupId::AUDIO_CLIP, *ctx.addresses.clip}, "priority"))
		    .to_equal(stored_text(SettingGroupId::AUDIO_CLIP, "priority", 2));
	});

	it("writes a kit row's bend range on its note row", _ {
		spec::SongFixture f = spec::make_kit_song();
		(void)spec::add_drum<SoundDrum>(f);
		const MenuContext ctx = clip_root(*f.song, f.clip);
		write(ctx, SettingGroupId::NOTE_ROW, "bendRange", 9);
		expect(recorded(*f.song, {SettingGroupId::NOTE_ROW, *ctx.addresses.note_row}, "bendRange")).to_equal("9");
	});

	it("writes a synth clip's arp on its clip", _ {
		spec::SongFixture f = spec::make_synth_song();
		const MenuContext ctx = clip_root(*f.song, f.clip);
		write(ctx, SettingGroupId::CLIP_ARP, "arpeggiator/numOctaves", 3);
		expect(recorded(*f.song, {SettingGroupId::CLIP_ARP, *ctx.addresses.clip}, "arpeggiator/numOctaves"))
		    .to_equal(stored_text(SettingGroupId::CLIP_ARP, "arpeggiator/numOctaves", 3));
		expect(static_cast<int32_t>(f.clip->arpSettings.numOctaves))
		    .to_equal(std::stoi(stored_text(SettingGroupId::CLIP_ARP, "arpeggiator/numOctaves", 3)));
	});

	it("writes a kit row's arp on its lane, leaving the kit clip's", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* drum = spec::add_drum<SoundDrum>(f);
		const MenuContext ctx = clip_root(*f.song, f.clip);
		const std::string kit_before =
		    recorded(*f.song, {SettingGroupId::CLIP_ARP, *ctx.addresses.clip}, "arpeggiator/numOctaves");
		write(ctx, SettingGroupId::CLIP_ARP, "arpeggiator/numOctaves", 4);
		expect(recorded(*f.song, {SettingGroupId::LANE_ARP, *ctx.addresses.lane}, "arpeggiator/numOctaves"))
		    .to_equal(stored_text(SettingGroupId::LANE_ARP, "arpeggiator/numOctaves", 4));
		expect(static_cast<int32_t>(drum->recordedArp().numOctaves)) // what the render plays from the take
		    .to_equal(std::stoi(stored_text(SettingGroupId::LANE_ARP, "arpeggiator/numOctaves", 4)));
		expect(recorded(*f.song, {SettingGroupId::CLIP_ARP, *ctx.addresses.clip}, "arpeggiator/numOctaves"))
		    .to_equal(kit_before);
	});

	it("writes a kit row's arp across every lane that takes it, with affect-entire held", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* sound = spec::add_drum<SoundDrum>(f);
		auto* midi = spec::add_drum<MIDIDrum>(f);
		MenuContext ctx = clip_root(*f.song, f.clip);
		ctx.addresses.affect_entire = true;
		write(ctx, SettingGroupId::CLIP_ARP, "arpeggiator/numOctaves", 4);
		const std::string want = stored_text(SettingGroupId::LANE_ARP, "arpeggiator/numOctaves", 4);
		for (Drum* drum : std::initializer_list<Drum*>{sound, midi}) {
			const deluge::project::LaneAddress lane{*f.instrument->id(), *drum->id()};
			expect(recorded(*f.song, {SettingGroupId::LANE_ARP, lane}, "arpeggiator/numOctaves")).to_equal(want);
		}
	});

	it("seeds a lane's arp record with the arp its row plays before writing one of its settings", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			drum->writeDoc()->arp.write().reset(); // as a lane the song never recorded an arp for
		}
		drum->arpSettings.numOctaves = 3; // the render's working arp, which no seed reads
		const MenuContext ctx = clip_root(*f.song, f.clip);
		write(ctx, SettingGroupId::CLIP_ARP, "arpeggiator/stepRepeat", 2);
		expect(recorded(*f.song, {SettingGroupId::LANE_ARP, *ctx.addresses.lane}, "arpeggiator/numOctaves"))
		    .to_equal(std::to_string(deluge::model::new_row_arp(DrumType::MIDI).numOctaves));
	});

	it("answers a clip's played bend ranges, a kit row's note tails and an arp's preset as the engine holds them", _ {
		const bind::Ports& ports = deluge::gui::shell_host::host_ports();
		spec::SongFixture midi = spec::make_midi_song();
		const MenuContext on_midi = clip_root(*midi.song, midi.clip);
		const SettingAddress values{SettingGroupId::CLIP_VALUES, *on_midi.addresses.clip};
		auto& params = static_cast<InstrumentClip*>(midi.clip)->paramManager;
		if (params.getExpressionParamSet() == nullptr) {
			expect(ports.tracks->played_bend_range(values, 0)).to_equal(static_cast<int32_t>(FlashStorage::defaultBendRange[0]));
			expect(ports.tracks->played_bend_range(values, 1)).to_equal(static_cast<int32_t>(FlashStorage::defaultBendRange[1]));
		}
		ExpressionParamSet* expression = params.getOrCreateExpressionParamSet();
		expression->setBendRange(BEND_RANGE_MAIN, 3);
		expression->setBendRange(BEND_RANGE_FINGER_LEVEL, 33);
		expect(ports.tracks->played_bend_range(values, 0)).to_equal(3);
		expect(ports.tracks->played_bend_range(values, 1)).to_equal(33);

		spec::SongFixture kit = spec::make_kit_song();
		auto* drum = spec::add_drum<SoundDrum>(kit);
		const MenuContext row = clip_root(*kit.song, kit.clip);
		alignas(ModelStackWithAutoParam) char drum_memory[MODEL_STACK_MAX_SIZE];
		expect(ports.controls->allows_note_tails(*row.addresses.slot, std::nullopt))
		    .to_equal(drum->allowNoteTails(spec::drum_stack(drum_memory, *drum)->addSoundFlags(),
		                                   /*disregardSampleLoop=*/true));
		drum->arpSettings.mode = ArpMode::ARP;
		expect(ports.controls->allows_note_tails(*row.addresses.slot, std::nullopt)).to_be_true(); // an arp holds its notes

		spec::SongFixture synth = spec::make_synth_song();
		const MenuContext ctx = clip_root(*synth.song, synth.clip);
		const SettingAddress arp{SettingGroupId::CLIP_ARP, *ctx.addresses.clip};
		deluge::edits::Context edits{*synth.song, synth.song->project};
		deluge::edits::SetSetting custom{arp, "arpeggiator/preset", Value::make_text("custom")};
		expect(deluge::edits::apply(edits, custom)).to_equal(Error::NONE);
		expect(static_cast<int>(ports.tracks->arp_preset(arp))).to_equal(6);
	});

	it("answers a kit row's note tails from the clip its kit plays when no clip of the kit is current", _ {
		const bind::Ports& ports = deluge::gui::shell_host::host_ports();
		spec::SongFixture kit = spec::make_kit_song();
		auto* drum = spec::add_drum<SoundDrum>(kit);
		const MenuContext row = clip_root(*kit.song, kit.clip);
		// The row's envelope never sustains, so it holds no tails.
		PatchedParamSet* patched = kit.clip->getNoteRowForDrum(drum)->paramManager.getPatchedParamSet();
		patched->params[deluge::modulation::params::LOCAL_ENV_0_SUSTAIN].setBase(
		    *patched->docForParam(deluge::modulation::params::LOCAL_ENV_0_SUSTAIN), patched->baselineOf(deluge::modulation::params::LOCAL_ENV_0_SUSTAIN), std::numeric_limits<int32_t>::min());
		patched->params[deluge::modulation::params::LOCAL_ENV_0_RELEASE].setBase(
		    *patched->docForParam(deluge::modulation::params::LOCAL_ENV_0_RELEASE), patched->baselineOf(deluge::modulation::params::LOCAL_ENV_0_RELEASE), std::numeric_limits<int32_t>::max());
		OutputPeek::active_clip(*kit.instrument) = kit.clip;
		kit.song->setCurrentClip(nullptr);
		expect(ports.controls->allows_note_tails(*row.addresses.slot, std::nullopt)).to_be_false();
		kit.song->setCurrentClip(kit.clip);
		OutputPeek::active_clip(*kit.instrument) = nullptr;
	});

	it("answers whether a kit would take a whole folder as main's sample browser asks it", _ {
		const bind::SoundFacts& sound = *deluge::gui::shell_host::host_ports().sound;
		spec::SongFixture kit = spec::make_kit_song();
		auto* first = spec::add_drum<SoundDrum>(kit);
		const deluge::project::SlotAddress first_slot{deluge::project::SlotAddress::Kind::DRUM, *first->id()};
		expect(sound.kit_takes_whole_folder(first_slot)).to_be_true(); // the one drum, on row 0
		auto* second = spec::add_drum<SoundDrum>(kit);
		const deluge::project::SlotAddress second_slot{deluge::project::SlotAddress::Kind::DRUM, *second->id()};
		expect(sound.kit_takes_whole_folder(first_slot)).to_be_false(); // two drums
		expect(sound.kit_takes_whole_folder(second_slot)).to_be_false();

		spec::SongFixture synth = spec::make_synth_song();
		const deluge::project::SlotAddress synth_slot{deluge::project::SlotAddress::Kind::OUTPUT,
		                                              *synth.instrument->id()};
		expect(sound.kit_takes_whole_folder(synth_slot)).to_be_false();
		expect(deluge::gui::shell_host::host_ports().card->sample_load_in_flight()).to_be_false();
	});
});

CPPSPEC_SPEC(model_targets)

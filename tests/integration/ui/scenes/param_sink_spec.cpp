// A param menu's writes go through the app's sink as their Edit, and its reads come from the app's facts: a write lands
// in the engine and the record on each owner a menu edits; with affect-entire held on a kit row it reaches every sound
// drum with a row; it sends MIDI-follow feedback as legacy's param items do; and the fact gives the value the param
// plays where automation moves it.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "model/edits/write_recorder.h"
#include "modulation/params/param.h"
#include "plugin/types/param.h"
#include "processing/players/playing_value.h"
#include "project/clip_address.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/owner_plugin.h"
#include "support/lane_stacks.h"
#include "support/param_values.h"
#include "ui/controls/facts.h"
#include "ui/controls/knob_focus.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/sound_facts.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"

#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "host/chains/params.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/set_param_value.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/baselines.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/while_recording.h"

#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using bind::Addresses;
using bind::ChainOwner;
using bind::Target;
using deluge::project::ParamAddress;

namespace {

constexpr Target kSoundLpf{.kind = Target::Kind::PARAM, .param = deluge::instruments::classic::params::kLpfFrequency};
constexpr Target kChainLpf{.kind = Target::Kind::PARAM,
                           .param = deluge::host::chains::param::kLpfFrequency,
                           .param_table = bind::ParamTable::CHAIN};

/// The value the engine's param at @p address plays.
std::optional<int32_t> playing(Song& song, const ParamAddress& address) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* stack = deluge::test::param_stack_at(song, address, memory);
	return stack != nullptr ? std::optional{deluge::players::shownValue(*stack)} : std::nullopt;
}

/// Writes @p word through the app's sink at @p where; whether the engine and the record then hold it.
bool sink_lands(Song& song, const Target& target, const Addresses& where, int32_t word) {
	bind::WriteRequest request{.target = target, .where = where, .param_value = word};
	deluge::gui::shell_host::host_ports().writes->write(request);
	const std::optional<ParamAddress> address = bind::param_address(target, where);
	if (!address || playing(song, *address) != word) {
		return false;
	}
	const deluge::project::DocAutoParam* record = song.project.resolve_param(*address, deluge::edits::recorder());
	return record == nullptr || base_value(deluge::project::baseline_for(song.project, *address), *record) == word;
}

Addresses on_synth(const spec::SongFixture& synth) {
	return {.slot = deluge::project::SlotAddress{deluge::project::SlotAddress::Kind::OUTPUT, *synth.instrument->id()},
	        .clip = deluge::project::ClipAddress{synth.clip->id()}};
}

ParamAddress synth_lpf(const spec::SongFixture& synth) {
	return {.owner = deluge::project::OwnerId::instrument(*synth.instrument->id()),
	        .space = deluge::project::ParamSpace::ENGINE,
	        .id = kSoundLpf.param,
	        .clip_id = synth.clip->id()};
}

/// The audio sample time MIDI follow stamps on the LPF frequency's CC while @p write runs on @p synth's active
/// context, as legacy stamps it on every feedback send; nullopt where no CC carries the param.
std::optional<uint32_t> feedback_stamp(spec::SongFixture& synth, const std::function<void()>& write) {
	synth.song->setCurrentClip(synth.clip);
	const auto saved_type = midiEngine.midiFollowFeedbackChannelType;
	const LearnedMIDI saved_a = midiEngine.midiFollowChannelType[0];
	midiEngine.midiFollowFeedbackChannelType = MIDIFollowFeedbackChannelType::A;
	midiEngine.midiFollowChannelType[0].channelOrZone = 0;
	Song* const saved_song = currentSong;
	deluge::ui::scenes::spec::make_current(synth.song);
	deluge::gui::shell_host::focus_knobs_on(synth.clip, false);
	deluge::ui::scenes::spec::make_current(saved_song);
	const std::optional<deluge::project::ParamTarget> target =
	    deluge::bridge::targetOf(deluge::project::OwnerPlugin::INSTRUMENT, deluge::modulation::params::Kind::Patched,
		                         deluge::modulation::params::LOCAL_LPF_FREQ);
	const std::optional<uint8_t> follows =
	    target ? midiFollow.ccOf(deluge::project::OwnerPlugin::INSTRUMENT, *target) : std::nullopt;
	const int32_t cc = follows ? *follows : MIDI_CC_NONE;
	const uint32_t timer = AudioEngine::audioSampleTimer;
	AudioEngine::audioSampleTimer = 987654;
	if (cc != MIDI_CC_NONE) {
		midiFollow.timeLastCCSent[cc] = 0;
	}
	write();
	const uint32_t sent = cc != MIDI_CC_NONE ? midiFollow.timeLastCCSent[cc] : 0;
	AudioEngine::audioSampleTimer = timer;
	deluge::gui::shell_host::release_knobs();
	midiEngine.midiFollowFeedbackChannelType = saved_type;
	midiEngine.midiFollowChannelType[0] = saved_a;
	return cc != MIDI_CC_NONE ? std::optional{sent} : std::nullopt;
}

/// @p synth's cable from @p source to @p destination as a CABLE target.
Target cable_target(PatchSource source, int32_t destination) {
	deluge::instruments::classic::patch::CableTarget descriptor =
	    deluge::instruments::classic::patch::CableTarget::param(destination);
	return {.kind = Target::Kind::CABLE, .param = deluge::bridge::cable_depth(source, descriptor)};
}

/// The engine's cable from @p source to @p destination on @p synth, or null.
PatchCable* engine_cable(const spec::SongFixture& synth, PatchSource source, int32_t destination) {
	PatchCableSet& set = *synth.clip->paramManager.getPatchCableSet();
	deluge::instruments::classic::patch::CableTarget descriptor =
	    deluge::instruments::classic::patch::CableTarget::param(destination);
	const uint8_t index = set.getPatchCableIndex(source, descriptor);
	return index == 255 ? nullptr : &set.patchCables[index];
}

} // namespace

// clang-format off
describe param_sink("a param menu's writes and reads through the app", ${
	it("writes each owner's param through its Edit", _ {
		spec::SongFixture synth = spec::make_synth_song();
		expect(sink_lands(*synth.song, kSoundLpf,
		                  {.slot = deluge::project::SlotAddress{deluge::project::SlotAddress::Kind::OUTPUT,
		                                                        *synth.instrument->id()},
		                   .clip = deluge::project::ClipAddress{synth.clip->id()}},
		                  0x11111111))
		    .to_be_true();

		spec::SongFixture kit = spec::make_kit_song();
		auto* drum = spec::add_drum<SoundDrum>(kit);
		const deluge::project::ClipAddress kitClip{kit.clip->id()};
		expect(sink_lands(*kit.song, kSoundLpf,
		                  {.slot = deluge::project::SlotAddress{deluge::project::SlotAddress::Kind::DRUM, *drum->id()},
		                   .clip = kitClip},
		                  0x22222222))
		    .to_be_true();
		expect(sink_lands(*kit.song, kChainLpf,
		                  {.chain = deluge::project::ChainAddress{deluge::project::ChainAddress::Kind::OUTPUT,
		                                                          *kit.instrument->id()},
		                   .chain_owner = ChainOwner::Kit,
		                   .clip = kitClip},
		                  0x33333333))
		    .to_be_true();
		expect(sink_lands(*kit.song, kChainLpf,
		                  {.chain = deluge::project::ChainAddress{deluge::project::ChainAddress::Kind::SONG},
		                   .chain_owner = ChainOwner::Song},
		                  0x44444444))
		    .to_be_true();

		spec::AudioSongFixture audio = spec::make_audio_clip_song();
		expect(sink_lands(*audio.song, kChainLpf,
		                  {.chain = deluge::project::ChainAddress{deluge::project::ChainAddress::Kind::OUTPUT,
		                                                          *audio.output->id()},
		                   .chain_owner = ChainOwner::AudioTrack,
		                   .clip = deluge::project::ClipAddress{audio.clip->id()}},
		                  0x55555555))
		    .to_be_true();
	});

	it("writes every sound drum with a row under affect-entire, as one Edit", _ {
		spec::SongFixture kit = spec::make_kit_song();
		auto* first = spec::add_drum<SoundDrum>(kit);
		auto* second = spec::add_drum<SoundDrum>(kit);
		const Addresses where{.slot = deluge::project::SlotAddress{deluge::project::SlotAddress::Kind::DRUM, *first->id()},
		                      .kit_output = *kit.instrument->id(),
		                      .affect_entire = true,
		                      .clip = deluge::project::ClipAddress{kit.clip->id()}};
		deluge::gui::shell_host::host_ports().writes->write({.target = kSoundLpf, .where = where, .param_value = 0x66666666});
		const auto at = [&](Drum& d) {
			return playing(*kit.song, ParamAddress{.owner = deluge::project::OwnerId::drum(*d.id()),
			                                       .space = deluge::project::ParamSpace::ENGINE,
			                                       .id = kSoundLpf.param,
			                                       .clip_id = kit.clip->id()});
		};
		expect(at(*first)).to_equal(std::optional{0x66666666});
		expect(at(*second)).to_equal(std::optional{0x66666666});
	});

	it("sends MIDI-follow feedback for the param it writes", _ {
		spec::SongFixture synth = spec::make_synth_song();
		const std::optional<uint32_t> sent = feedback_stamp(synth, [&] {
			deluge::gui::shell_host::host_ports().writes->write({.target = kSoundLpf, .where = on_synth(synth), .param_value = 0x12345678});
		});
		expect(sent).to_equal(std::optional{987654u});
	});

	it("creates and sets a cable through a CABLE request", _ {
		spec::SongFixture synth = spec::make_synth_song();
		const Target cable = cable_target(PatchSource::Envelope1, deluge::modulation::params::LOCAL_LPF_RESONANCE);
		expect(deluge::gui::shell_host::host_ports().writes->write({.target = cable,
		                                      .where = on_synth(synth),
		                                      .param_value = 0x12345678,
		                                      .polarity = deluge::instruments::classic::Polarity::Bipolar}))
		    .to_be_true();
		PatchCable* made = engine_cable(synth, PatchSource::Envelope1, deluge::modulation::params::LOCAL_LPF_RESONANCE);
		expect(made).not_().to_be_null();
		if (made != nullptr) {
			expect(made->polarity).to_equal(Polarity::Bipolar);
			expect(cableValueForTest(*synth.clip->paramManager.getPatchCableSet(), *made)).to_equal(0x12345678);
		}
	});

	it("flips an existing cable's polarity through a polarity-only CABLE request, leaving its strength", _ {
		spec::SongFixture synth = spec::make_synth_song();
		const Target cable = cable_target(PatchSource::Envelope1, deluge::modulation::params::LOCAL_LPF_RESONANCE);
		(void)deluge::gui::shell_host::host_ports().writes->write({.target = cable,
		                                     .where = on_synth(synth),
		                                     .param_value = 0x12345678,
		                                     .polarity = deluge::instruments::classic::Polarity::Bipolar});
		expect(deluge::gui::shell_host::host_ports().writes->write({.target = cable,
		                                      .where = on_synth(synth),
		                                      .polarity = deluge::instruments::classic::Polarity::Unipolar,
		                                      .polarity_only = true}))
		    .to_be_true();
		PatchCable* existing =
		    engine_cable(synth, PatchSource::Envelope1, deluge::modulation::params::LOCAL_LPF_RESONANCE);
		expect(existing).not_().to_be_null();
		if (existing != nullptr) {
			expect(existing->polarity).to_equal(Polarity::Unipolar);
			expect(cableValueForTest(*synth.clip->paramManager.getPatchCableSet(), *existing)).to_equal(0x12345678);
		}
	});

	it("writes a param by address over a region without sending MIDI-follow feedback", _ {
		spec::SongFixture synth = spec::make_synth_song();
		const ParamAddress lpf = synth_lpf(synth);
		bool taken = false;
		const std::optional<uint32_t> sent =
		    feedback_stamp(synth, [&] { taken = deluge::gui::shell_host::host_ports().controls_sink->write_param(lpf, 0x10000000, 0, 24, deluge::ui::controls::Resolution::Knob); });
		expect(taken).to_be_true();
		expect(sent).to_equal(std::optional{0u});
		const deluge::project::DocAutoParam* record = synth.song->project.resolve_param(lpf, deluge::edits::recorder());
		expect(record).not_().to_be_null();
		if (record != nullptr) {
			expect(record->nodes().empty()).to_be_false();
		}
	});

	it("deletes a param's automation by address, one undo step", _ {
		spec::SongFixture synth = spec::make_synth_song();
		const ParamAddress lpf = synth_lpf(synth);
		expect(deluge::gui::shell_host::host_ports().controls_sink->write_param(lpf, 0x10000000, 0, 24, deluge::ui::controls::Resolution::Knob)).to_be_true();
		changeRootUI(&sessionView); // an undo step opens only with a view as the current UI
		actionLogger.deleteAllLogs();
		expect(deluge::gui::shell_host::host_ports().writes->delete_automation(lpf)).to_be_true();
		expect(synth.song->project.resolve_param(lpf, deluge::edits::recorder())->nodes().empty()).to_be_true();
		Action* action = actionLogger.firstAction[BEFORE];
		expect(action).not_().to_be_null();
		if (action != nullptr) {
			expect(action->nextAction).to_be_null();
		}
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(synth.song->project.resolve_param(lpf, deluge::edits::recorder())->nodes().empty()).to_be_false();
		actionLogger.deleteAllLogs();
		nullifyUIs();
	});

	it("refuses each request on an owner that does not resolve, and says so", _ {
		spec::SongFixture synth = spec::make_synth_song();
		Addresses nowhere = on_synth(synth);
		nowhere.slot->id += 1000;
		ParamAddress lpf = synth_lpf(synth);
		lpf.owner.id += 1000;
		const Target cable = cable_target(PatchSource::Envelope1, deluge::modulation::params::LOCAL_LPF_RESONANCE);
		expect(deluge::gui::shell_host::host_ports().writes->write({.target = cable, .where = nowhere, .param_value = 1})).to_be_false();
		expect(deluge::gui::shell_host::host_ports().controls_sink->write_param(lpf, 0x10000000, 0, 0, deluge::ui::controls::Resolution::Knob)).to_be_false();
		expect(deluge::gui::shell_host::host_ports().writes->delete_automation(lpf)).to_be_false();
	});

	it("keeps one sound's cables when another's are read", _ {
		spec::SongFixture a = spec::make_synth_song();
		spec::SongFixture b = spec::make_synth_song();
		Song* const saved = currentSong;
		deluge::ui::scenes::spec::make_current(a.song);
		(void)deluge::gui::shell_host::host_ports().writes->write({.target = cable_target(PatchSource::Envelope1,
		                                                            deluge::modulation::params::LOCAL_LPF_RESONANCE),
		                                     .where = on_synth(a),
		                                     .param_value = 0x01000000});
		const bind::SoundFacts& sound = *deluge::gui::shell_host::host_ports().sound;
		const auto first = sound.cables(synth_lpf(a));
		std::vector<deluge::plugin::ParamId> held;
		for (const bind::CableFact& cable : first) {
			held.push_back(cable.depth);
		}
		deluge::ui::scenes::spec::make_current(b.song);
		deluge::instruments::classic::patch::CableTarget other = deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_HPF_RESONANCE);
		(void)deluge::gui::shell_host::host_ports().writes->write({.target = cable_target(PatchSource::Random,
		                                                            deluge::modulation::params::LOCAL_HPF_RESONANCE),
		                                     .where = on_synth(b),
		                                     .param_value = 0x01000000});
		(void)sound.cables(synth_lpf(b));
		deluge::ui::scenes::spec::make_current(saved);
		expect(held.empty()).to_be_false();
		expect(first.size()).to_equal(held.size());
		bool same = first.size() == held.size();
		for (size_t i = 0; same && i < held.size(); ++i) {
			same = first[i].depth == held[i];
		}
		expect(same).to_be_true();
	});

	it("reads the clip value where automation moves it, the layer a turn edits (#5425)", _ {
		spec::SongFixture synth = spec::make_synth_song();
		const ParamAddress lpf{.owner = deluge::project::OwnerId::instrument(*synth.instrument->id()),
		                       .space = deluge::project::ParamSpace::ENGINE,
		                       .id = kSoundLpf.param,
		                       .clip_id = synth.clip->id()};
		deluge::edits::Context ctx{*synth.song, synth.song->project};
		deluge::edits::SetParamValue early{lpf, 0x10000000, deluge::project::WhileRecording::Record, 0, 24};
		deluge::edits::SetParamValue late{lpf, 0x70000000, deluge::project::WhileRecording::Record, 48, 24};
		(void)deluge::edits::apply(ctx, early);
		(void)deluge::edits::apply(ctx, late);
		const deluge::ui::controls::Facts& facts = *deluge::gui::shell_host::host_ports().controls;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		std::optional<int32_t> read[2];
		int i = 0;
		for (const uint32_t pos : {4u, 52u}) {
			ModelStackWithAutoParam* stack = deluge::test::param_stack_at(*synth.song, lpf, memory);
			stack->autoParam->setPlayPos(pos, stack, false);
			read[i] = facts.param_value(lpf);
			++i;
		}
		const deluge::project::DocAutoParam* lane = synth.song->project.resolve_param(lpf, deluge::edits::recorder());
		const std::optional<int64_t> clip_value =
		    lane != nullptr ? std::optional{deluge::project::clip_value(
		                          deluge::project::baseline_for(synth.song->project, lpf), *lane)}
		                    : std::nullopt;
		expect(std::pair{read[0], read[1]})
		    .to_equal(std::pair{clip_value.transform([](int64_t v) { return static_cast<int32_t>(v); }),
		                        clip_value.transform([](int64_t v) { return static_cast<int32_t>(v); })});
		const ParamAddress nowhere{.owner = deluge::project::OwnerId::instrument(*synth.instrument->id() + 1000),
		                           .space = deluge::project::ParamSpace::ENGINE,
		                           .id = kSoundLpf.param,
		                           .clip_id = synth.clip->id()};
		expect(facts.param_value(nowhere).has_value()).to_be_false();
	});
});

CPPSPEC_SPEC(param_sink)

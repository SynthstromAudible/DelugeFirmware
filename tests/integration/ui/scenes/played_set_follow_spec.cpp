/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief A player's set taking new published bases off the render (PlayedSetCore::follow_bases, run before a stopped
/// write's command): a lane that gained nodes since the set was bound, with no rebind and no render follow since, is an
/// automated lane, and keeps what it plays when another param is written.

#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/midi_cc_model.h"
#include "model/edits/set_param_value.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "processing/players/clip_player.h"
#include "processing/players/player_block.h"
#include "processing/players/player_commands.h"
#include "processing/players/sound_player.h"
#include "processing/sound/sound_instrument.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"

#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/current_song.h"
#include "support/spec_main.h"

#include <cstdint>
#include <optional>

using namespace deluge::ui::scenes;
using deluge::project::OwnerId;
using deluge::project::ParamAddress;
using deluge::project::ParamSpace;
namespace params = deluge::modulation::params;

namespace {

constexpr int32_t kBase = 1 << 20;       ///< each lane's base at the bind
constexpr int32_t kNewBase = -(1 << 26); ///< the base the automated lane takes after the bind
constexpr int32_t kNodeValue = 1 << 28;  ///< the automated lane's node value

/// Give @p collection's lane @p key a node of kNodeValue at 0 and the base kNewBase, published, as a write that
/// automates a lane after its player bound does.
void automate_after_bind(ParamCollection& collection, int32_t key) {
	{
		deluge::project::EditGuard guard{deluge::project::ModelEdit::PARAM_STORE};
		const deluge::project::LaneWriteScope scope{
		    deluge::project::LaneWrite::Load}; // the spec's seed: no step holds it
		const int32_t baseline = collection.baselineOf(key);
		deluge::project::DocAutoParam& lane = *collection.findDocParamForKey(key);
		const int32_t i = *lane.write_nodes().insertSorted(0);
		deluge::project::set_node_value(baseline, lane, lane.write_nodes()[i], kNodeValue);
		deluge::project::set_base(lane, baseline, kNewBase);
	}
	deluge::modulation::markLanesChanged(collection);
	deluge::modulation::publishDirtyLanes(true);
}

/// Set @p collection's lane @p key's base to kBase, published.
void set_base(ParamCollection& collection, int32_t key) {
	{
		deluge::project::EditGuard guard{deluge::project::ModelEdit::PARAM_STORE};
		const deluge::project::LaneWriteScope scope{
		    deluge::project::LaneWrite::Load}; // the spec's seed: no step holds it
		const int32_t baseline = collection.baselineOf(key);
		deluge::project::set_base(*collection.findDocParamForKey(key), baseline, kBase);
	}
	deluge::modulation::markLanesChanged(collection);
	deluge::modulation::publishDirtyLanes(true);
}

ParamAddress cc_at(const InstrumentClip& clip, uint32_t cc) {
	return {.owner = OwnerId::clip(clip.id()), .space = ParamSpace::MIDI_CC, .id = {cc}};
}

/// A knob's write of @p value at @p address.
bool turn(::Song& song, const ParamAddress& address, int32_t value) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetParamValue write{address, value, 0, 0, deluge::edits::SetParamValue::Resolve::WRITE};
	return deluge::edits::apply(ctx, write) == Error::NONE;
}

} // namespace

describe played_set_follow(
    "a player's set taking new bases off the render", $ {
	    it(
	        "leaves a MIDI CC lane automated since the bind alone when another CC is written stopped", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        deluge::test::make_current(f.song);
		        const ParamAddress clip{.owner = OwnerId::clip(f.clip->id())};
		        for (const uint8_t cc : {uint8_t{106}, uint8_t{119}}) {
			        expect(deluge::edits::midi_ccs::ensure(*f.song, clip, cc, deluge::edits::midi_ccs::Record::No)
			                   .has_value())
			            .to_equal(true);
		        }
		        MIDIParamCollection& ccs = *f.clip->paramManager.getMIDIParamCollection();
		        set_base(ccs, 119);
		        deluge::players::ClipPlayer& player = f.instrument->clip_player();
		        player.bind(f.clip);
		        expect(player.played(ccs, 119)).to_equal(std::optional<int32_t>{kBase});
		        // CC 119 gains a node after the bind; the set is not rebound and the render does not follow it
		        automate_after_bind(ccs, 119);
		        player.grabbed(ccs, 119, 0, f.clip->loopLength());
		        expect(player.played(ccs, 119)).to_equal(std::optional<int32_t>{kNodeValue});
		        // A stopped write to CC 106 takes the published bases first: CC 119 has nodes, so it keeps its value
		        expect(turn(*f.song, cc_at(*f.clip, 106), 1 << 27)).to_equal(true);
		        expect(player.played(ccs, 119)).to_equal(std::optional<int32_t>{kNodeValue});
		        player.unbind();
		        deluge::test::make_current(nullptr);
	        });

	    it(
	        "leaves a sound's param automated since the bind alone when another param is written stopped", _ {
		        spec::SongFixture f = spec::make_synth_song();
		        deluge::test::make_current(f.song);
		        auto& synth = *static_cast<SoundInstrument*>(f.instrument);
		        PatchedParamSet& patched = *f.clip->paramManager.getPatchedParamSet();
		        set_base(patched, params::LOCAL_LPF_FREQ);
		        alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		        (void)synth.setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip),
		                                  PgmChangeSend::NEVER);
		        synth.bindPlayer();
		        expect(synth.player().plays(f.clip->paramManager)).to_equal(true);
		        expect(synth.player().patched(params::LOCAL_LPF_FREQ)).to_equal(kBase);
		        // The cutoff gains a node after the bind; the player is not rebound and the render does not follow it
		        automate_after_bind(patched, params::LOCAL_LPF_FREQ);
		        synth.player().grabbed(patched, params::LOCAL_LPF_FREQ, 0, f.clip->loopLength());
		        expect(synth.player().patched(params::LOCAL_LPF_FREQ)).to_equal(kNodeValue);
		        // A stopped write to the resonance posts its value, taking the published bases first: the cutoff has
		        // nodes, so it keeps its value
		        deluge::players::postPlayed(patched, params::LOCAL_LPF_RESONANCE,
		                                    deluge::players::PlayerCommand::Kind::TEMPORARY, 1 << 27);
		        expect(synth.player().patched(params::LOCAL_LPF_RESONANCE)).to_equal(1 << 27);
		        expect(synth.player().patched(params::LOCAL_LPF_FREQ)).to_equal(kNodeValue);
		        synth.player().unbind();
		        deluge::test::make_current(nullptr);
	        });

	    it(
	        "a set bound before its collection's first publish plays its published base", _ {
		        spec::SongFixture f = spec::make_synth_song();
		        deluge::test::make_current(f.song);
		        // A synth and clip made in the current song: no publish point has run since its collections were made
		        SoundInstrument& synth = *spec::add_session_synth(f, "1");
		        auto* clip = static_cast<InstrumentClip*>(f.song->live.clips.session_clips[0]); // the newest
		        expect(clip->output).to_equal(static_cast<Output*>(&synth));
		        PatchedParamSet& patched = *clip->paramManager.getPatchedParamSet();
		        expect(patched.published()).to_be_null();
		        // Making it active binds the synth's player, on the interaction tier
		        alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		        (void)synth.setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, clip),
		                                  PgmChangeSend::NEVER);
		        synth.bindPlayer();
		        expect(patched.published()).not_().to_be_null();
		        const int32_t bound = synth.player().patched(params::LOCAL_LPF_FREQ);
		        const uint32_t reads = deluge::modulation::renderUnpublishedReads;
		        {
			        const deluge::memory::RenderBlock block;
			        deluge::players::playBlock(*f.song);
		        }
		        expect(deluge::modulation::renderUnpublishedReads - reads).to_equal(0u);
		        expect(synth.player().patched(params::LOCAL_LPF_FREQ)).to_equal(bound);
		        synth.player().unbind();
		        deluge::test::make_current(nullptr);
	        });

	    it(
	        "a bind leaves a published set's snapshot to the operation's publish", _ {
		        spec::SongFixture f = spec::make_synth_song();
		        deluge::test::make_current(f.song);
		        auto& synth = *static_cast<SoundInstrument*>(f.instrument);
		        PatchedParamSet& patched = *f.clip->paramManager.getPatchedParamSet();
		        set_base(patched, params::LOCAL_LPF_FREQ);
		        const deluge::modulation::LaneSnapshot* const before = patched.published();
		        expect(before).not_().to_be_null();
		        // An edit the operation has not published yet: the render keeps playing the snapshot it has
		        {
			        deluge::project::EditGuard guard{deluge::project::ModelEdit::PARAM_STORE};
			        const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Load};
			        const int32_t baseline = patched.baselineOf(params::LOCAL_LPF_FREQ);
			        deluge::project::set_base(*patched.findDocParamForKey(params::LOCAL_LPF_FREQ), baseline, kNewBase);
		        }
		        deluge::modulation::markLanesChanged(patched);
		        alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		        (void)synth.setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip),
		                                  PgmChangeSend::NEVER);
		        synth.bindPlayer();
		        expect(patched.published()).to_equal(before);
		        expect(synth.player().patched(params::LOCAL_LPF_FREQ)).to_equal(kBase);
		        // The operation's publish takes the edit
		        deluge::modulation::publishDirtyLanes(true);
		        expect(patched.published()).not_().to_equal(before);
		        synth.player().unbind();
		        deluge::test::make_current(nullptr);
	        });
    });

CPPSPEC_SPEC(played_set_follow)

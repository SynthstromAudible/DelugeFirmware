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

#include "processing/players/sound_player.h"
#include "board_config.h" // PLACE_SDRAM_TEXT: thread-mode work
#include "memory/heaps.h"
#include "model/output.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/cable_structure.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/params/tick_interpolation.h"
#include "modulation/patch/compiled_routing.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_block.h"
#include "processing/players/player_commands.h"
#include "processing/sound/sound.h"
#include "synth/matrix/program.h"
#include <algorithm>
#include <initializer_list>

namespace deluge::players {

namespace {

/// The most params a param set has.
constexpr std::size_t kMaxParams =
    std::max<std::size_t>(modulation::params::kNumParams, modulation::params::kMaxNumUnpatchedParams);

/// Keys 0 .. count - 1: a param set's lanes are keyed by their param.
std::span<const int32_t> param_keys(int32_t count) {
	static constexpr auto kKeys = [] {
		std::array<int32_t, kMaxParams> keys{};
		for (std::size_t i = 0; i < kMaxParams; i++) {
			keys[i] = static_cast<int32_t>(i);
		}
		return keys;
	}();
	return std::span<const int32_t>{kKeys}.first(
	    static_cast<std::size_t>(std::clamp<int32_t>(count, 0, static_cast<int32_t>(kMaxParams))));
}

int32_t count_of(const PublishedSource& source) {
	return source.bound() ? static_cast<ParamSet*>(source.collection())->getNumParams() : 0;
}

/// Bind @p set to @p source, a param set: a slot per param.
void bind_params(PlayedSetCore& set, const PublishedSource& source, const Position& at, bool floats) {
	if (!source.bound()) {
		set.unbind();
		return;
	}
	const int32_t count = std::min(count_of(source), static_cast<int32_t>(kMaxParams));
	// Which of its params interpolate in float (tempo)
	std::array<bool, kMaxParams> slots{};
	if (floats) {
		for (int32_t p = 0; p < count; p++) {
			slots[p] = source.collection()->interpolatesWithFloat(p);
		}
	}
	set.bind(source, param_keys(count), at,
	         floats ? std::span<const bool>{slots}.first(static_cast<std::size_t>(count)) : std::span<const bool>{});
}

/// Record @p binding on each collection of @p sources, or clear it where it is @p binding.
template <class S>
void mark(const S& sources, Binding* binding, Binding* self) {
	const auto one = [&](const PublishedSource& source) {
		if (ParamCollection* collection = source.collection()) {
			if (binding != nullptr || collection->binding() == self) {
				// One player per set: one bound before is told it no longer reads it
				if (Binding* previous = collection->binding();
				    binding != nullptr && previous != nullptr && previous != self) {
					previous->sourceGone(*collection);
				}
				collection->setBinding(binding);
			}
		}
	};
	one(sources.unpatched);
	one(sources.arp);
	if constexpr (requires { sources.patched; }) {
		one(sources.patched);
		one(sources.cables);
	}
}

template <class S>
bool reads(const S& sources, const ParamCollection& collection) {
	const auto is = [&](const PublishedSource& source) { return source.collection() == &collection; };
	bool found = is(sources.unpatched) || is(sources.arp);
	if constexpr (requires { sources.patched; }) {
		found = found || is(sources.patched) || is(sources.cables);
	}
	return found;
}

arp::Values values_of(const PlayedSetCore& set) {
	arp::Values values;
	for (std::size_t i = 0; i < arp::kParamCount; i++) {
		values.words[i] = set.value(static_cast<int32_t>(i));
	}
	return values;
}

void tick_samples_of(PlayedSetCore& set, int32_t samples, int32_t time_per_tick_inverse) {
	set.tick_samples(samples, time_per_tick_inverse);
}

/// Step slot @p s of @p set at @p advance's position, as AutoParam::processCurrentPos stepped its lane: the published
/// lane, or while recording its working copy with the drift-back written into it, the stray trailing node erased.
void step_lane(PlayedSetCore& set, int32_t s, const Advance& advance) {
	ParamCollection& collection = *set.source().collection();
	const int32_t key = set.key(s);
	const project::LaneView lane = set.source().lane(key);
	if (lane.empty()) {
		return;
	}
	// While recording, the lane plays (and the latch writes) its working copy; otherwise the render plays the published
	// lane, which it cannot change
	project::DocAutoParam* copy = memory::onRenderTier() ? modulation::workingCopy(collection, key) : nullptr;
	const bool plays_published = memory::onRenderTier() && copy == nullptr;
	lane_play::Context where = play_context(advance.at, set.float_interpolation(s));
	where.may_interpolate = true; // a manager's set stepped each lane interpolating: it ticked by ticks itself
	where.recording = advance.recording;
	// The kernel indexes the lane it is handed into the copy it writes: while recording they are one lane
	if constexpr (ALPHA_OR_BETA_VERSION) {
		if (copy != nullptr && lane.nodes.data() != copy->nodes.data()) {
			FREEZE_WITH_ERROR("E483");
		}
	}
	const int32_t before = set.value(s);
	const lane_play::Step step = lane_play::step(lane, set.state(s), where, copy, plays_published);
	if (step.at_node) {
		set.set_synced(s);
	}
	if (step.stray) {
		modulation::requestStrayNodeErased(collection, key, lane[lane.size() - 1].pos);
	}
	if (step.copy_written) {
		modulation::noteWorkingCopyWritten(*copy);
	}
	if (step.latched_without_copy) {
		modulation::noteLatchWithoutCopy();
	}
	// No node should be at or past the length: a lane it can change (a working copy, or the model's off the render)
	// loses it here
	if (step.at_node && !plays_published) {
		project::DocAutoParam* repaired = copy != nullptr ? copy : collection.findDocParamForKey(key);
		if (repaired != nullptr) {
			auto& nodes = repaired->nodes;
			if (!nodes.empty() && nodes[std::ssize(nodes) - 1].pos >= where.length) {
				nodes.erase(nodes.begin() + (std::ssize(nodes) - 1));
				if (copy != nullptr) {
					modulation::noteWorkingCopyWritten(*copy);
				}
			}
		}
	}
	set.bring_in(step.ticks_to_next);
	set.report(s, before);
}

/// Tell each collection @p sets are bound to that it was last played at @p at (it is being unbound).
void note_played_to(std::initializer_list<PlayedSetCore*> sets, const Position& at) {
	for (PlayedSetCore* set : sets) {
		if (set->bound()) {
			set->source().collection()->notePlayedTo(at.pos, at.length);
		}
	}
}

/// Whether any of @p sets has an automated lane, a set read from the model (which a recording changes with no publish)
/// recounted first.
bool sets_automated(std::initializer_list<PlayedSetCore*> sets) {
	bool any = false;
	for (PlayedSetCore* set : sets) {
		set->recount_automation();
		any = any || (set->bound() && set->any_automated());
	}
	return any;
}

/// Step each of @p sets due by now, as ParamManagerForTimeline::processCurrentPos stepped its collections: the
/// player's countdown and each set's, ticking by ticks first where it may not interpolate.
std::optional<int32_t> advance_sets(Schedule& schedule, const Advance& advance,
                                    std::initializer_list<PlayedSetCore*> sets) {
	if (!sets_automated(sets)) {
		return std::nullopt;
	}
	schedule.at = advance.at;
	schedule.ticks_skipped += advance.ticks_since_last;
	schedule.ticks_til_next -= advance.ticks_since_last;
	if (schedule.ticks_til_next > 0) {
		return schedule.ticks_til_next;
	}
	schedule.ticks_til_next = lane_play::kNoNextNode;
	const bool by_ticks = !advance.at.may_interpolate;
	for (PlayedSetCore* set : sets) {
		if (!set->bound() || !set->any_automated()) {
			continue;
		}
		// Ticks skipped belong to the span just finished, before a node reached now sets up the next one's increment
		if (by_ticks && set->interpolating_low()) {
			set->tick_ticks(schedule.ticks_skipped);
		}
		if (set->due(schedule.ticks_skipped)) {
			for (int32_t s = 0; s < set->count(); s++) {
				if (set->automated(s)) {
					step_lane(*set, s, advance);
				}
			}
		}
		// A node that just started an interpolation brings it back every few ticks to move it on
		if (by_ticks && set->interpolating_low()) {
			schedule.ticks_til_next = std::min(schedule.ticks_til_next,
			                                   ticksTilNextTickInterpolation(playbackHandler.getTimePerInternalTick()));
		}
		schedule.ticks_til_next = std::min(schedule.ticks_til_next, set->ticks_til_next());
	}
	schedule.ticks_skipped = 0;
	return schedule.ticks_til_next;
}

/// Apply @p command to its slot of @p set.
void apply_to(PlayedSetCore& set, const PlayerCommand& command) {
	const int32_t s = set.slot_of(command.key);
	if (s < 0) {
		return;
	}
	// A publish the render has not followed yet is older than this command: its bases are taken first, so the render's
	// next block cannot take one over the value this plays (off the render, the lanes are left to the render's follow)
	if (memory::onRenderTier()) {
		set.follow(Position{});
	}
	else {
		set.follow_bases();
	}
	const int32_t before = set.value(s);
	lane_play::PlayState& state = set.state(s);
	switch (command.kind) {
	case PlayerCommand::Kind::OVERRIDE:
		state.stop_interpolating();
		state.value = command.value;
		state.overriding = command.overriding;
		break;
	case PlayerCommand::Kind::LATCH:
		state.stop_interpolating();
		state.value = command.value;
		lane_play::latch(state);
		break;
	case PlayerCommand::Kind::TEMPORARY:
		if (!command.keeps_interpolation) {
			state.stop_interpolating();
		}
		state.value = command.value;
		break;
	case PlayerCommand::Kind::CANCEL_OVERRIDES:
		lane_play::cancel_override(state);
		break;
	}
	set.report(s, before);
}

/// Whichever of @p sets reads @p collection, or nullptr: one loop, not a copy of the caller's work per set.
[[gnu::noinline]] PlayedSetCore* set_reading(const ParamCollection& collection,
                                             std::initializer_list<PlayedSetCore*> sets) {
	for (PlayedSetCore* set : sets) {
		if (set->bound() && set->source().collection() == &collection) {
			return set;
		}
	}
	return nullptr;
}

/// The cursor of lane @p key in whichever of @p sets reads @p collection, or nullptr.
template <class... Sets>
const lane_play::PlayState* cursor_in(const ParamCollection& collection, int32_t key, const Sets&... sets) {
	const PlayedSetCore* set =
	    set_reading(collection, {const_cast<PlayedSetCore*>(static_cast<const PlayedSetCore*>(&sets))...});
	const int32_t slot = set != nullptr ? set->slot_of(key) : -1;
	return slot >= 0 ? &set->state(slot) : nullptr;
}

/// Call @p fn with the set of @p sets that reads @p collection.
template <class Fn, class... Sets>
void with_set(const ParamCollection& collection, Fn fn, Sets&... sets) {
	if (PlayedSetCore* set = set_reading(collection, {static_cast<PlayedSetCore*>(&sets)...})) {
		fn(*set);
	}
}

} // namespace

lane_play::Context play_context(const Position& at, bool float_interpolation) {
	return {.pos = at.pos,
	        .length = at.length,
	        .reversed = at.reversed,
	        .pingponged = at.pingponged,
	        .may_interpolate = at.may_interpolate,
	        .float_interpolation = float_interpolation,
	        .now = AudioEngine::audioSampleTimer};
}

SoundSources soundSourcesOf(ParamManagerForTimeline& manager) {
	SoundSources sources{.manager = &manager};
	sources.unpatched = PublishedSource{*manager.getUnpatchedParamSet()};
	sources.patched = PublishedSource{*manager.getPatchedParamSet()};
	sources.cables = PublishedSource{*manager.getPatchCableSet()};
	if (ArpParamSet* arp = manager.getArpParamSet()) {
		sources.arp = PublishedSource{*arp};
	}
	return sources;
}

TrackSources trackSourcesOf(ParamManagerForTimeline& manager) {
	TrackSources sources{.manager = &manager};
	sources.unpatched = PublishedSource{*manager.getUnpatchedParamSet()};
	if (ArpParamSet* arp = manager.getArpParamSet()) {
		sources.arp = PublishedSource{*arp};
	}
	return sources;
}

SoundPlayer::SoundPlayer() {
	unpatched_.listen(this, SetKind::UNPATCHED);
	patched_.listen(this, SetKind::PATCHED);
	cables_.listen(this, SetKind::CABLES);
	arp_.listen(this, SetKind::ARP);
}

SoundPlayer::SoundPlayer(Sound& owner) : SoundPlayer() {
	owner_ = &owner;
}

void SoundPlayer::changed(SetKind kind, int32_t key, int32_t old_value, int32_t new_value) {
#if ALPHA_OR_BETA_VERSION
	playerReactions++;
#endif
	if (owner_ != nullptr) {
		owner_->playedValueChanged(kind, key, old_value, new_value);
	}
}

SoundPlayer::~SoundPlayer() {
	unbind();
}

void SoundPlayer::bind(const Bound<SoundSources>& sources, const Position& at) {
	unbind();
	sources_ = sources;
	schedule_ = {.at = at}; // a new bind looks at its sets at the next advance
	const SoundSources& playing = sources_.playing();
	bind_params(unpatched_, playing.unpatched, at, true);
	bind_params(patched_, playing.patched, at, false);
	bind_params(arp_, playing.arp, at, false);
	bind_cables(playing.cables, at);
	mark(sources_.track, this, this);
	mark(sources_.clip, this, this);
	poison();
}

void SoundPlayer::poison() const {
#ifdef DELUGE_HOST
	for (const PlayedSetCore* set :
	     std::initializer_list<const PlayedSetCore*>{&unpatched_, &patched_, &cables_, &arp_}) {
		set->poison_cursors();
	}
#endif
}

void SoundPlayer::bind_cables(const PublishedSource& source, const Position& at) {
	if (!source.bound()) {
		cables_.unbind();
		hold_routing(nullptr);
		return;
	}
	// The snapshot's records and routing, which the render plays; before the first publish, the set's own
	const modulation::LaneSnapshot* snapshot = source.snapshot();
	const modulation::CableStructure structure =
	    (snapshot != nullptr && snapshot->routing() != nullptr)
	        ? modulation::CableStructure{.routing = snapshot->routing(), .records = snapshot->cables()}
	        : source.collection()->cableStructure();
	hold_routing(structure.routing);
	std::array<int32_t, kMaxNumPatchCables> keys{};
	const std::size_t count = std::min(structure.records.size(), keys.size());
	for (std::size_t c = 0; c < count; c++) {
		keys[c] = PatchCableSet::getParamId(structure.records[c].target, structure.records[c].source);
	}
	cables_.bind(source, std::span<const int32_t>{keys}.first(count), at);
}

void SoundPlayer::hold_routing(const modulation::CompiledRouting* routing) {
	if (routing == routing_) {
		return;
	}
	if (routing != nullptr) {
		routing->hold();
	}
	// The new one is ours before the old one is let go: letting go may free it
	const modulation::CompiledRouting* old = routing_;
	routing_ = routing;
	if (old != nullptr) {
		old->let_go();
	}
}

void SoundPlayer::unbind() {
	note_played_to({&unpatched_, &patched_, &cables_, &arp_}, schedule_.at);
	mark(sources_.track, nullptr, this);
	mark(sources_.clip, nullptr, this);
	sources_ = {};
	unpatched_.unbind();
	patched_.unbind();
	cables_.unbind();
	arp_.unbind();
	hold_routing(nullptr);
}

bool SoundPlayer::bound_to(const ParamCollection& collection) const {
	return reads(sources_.track, collection) || reads(sources_.clip, collection);
}

void SoundPlayer::follow(const Position& at) {
	unpatched_.follow(at);
	patched_.follow(at);
	arp_.follow(at);
	// A new routing (a recompile) lays the cables out again; otherwise each cable follows its lane
	const PublishedSource& cables = sources_.playing().cables;
	const modulation::LaneSnapshot* snapshot = cables.bound() ? cables.snapshot() : nullptr;
	if (snapshot != nullptr && snapshot->routing() != routing_) {
		// Each cable that survives the relayout plays on from its cursor; a new one derives where the clip stands
		const Cursors<kMaxNumPatchCables> kept = cables_.cursors();
		bind_cables(cables, at);
		(void)cables_.keep_from(kept);
	}
	else {
		cables_.follow(at);
	}
}

arp::Values SoundPlayer::arp_values() const {
	return values_of(arp_);
}

uint8_t SoundPlayer::usable_cables() const {
	return routing_ != nullptr ? routing_->num_usable() : 0;
}

const synth::matrix::MatrixProgram* SoundPlayer::program() const {
	return routing_ != nullptr ? routing_->program() : nullptr;
}

const synth::RoutedDestination* SoundPlayer::destination(int32_t p) const {
	return destination_in(routing_, p);
}

uint32_t SoundPlayer::sources_patched(int32_t globality) const {
	return routing_ != nullptr ? routing_->sources_patched(globality) : 0;
}

uint8_t SoundPlayer::cable_index(PatchSource source, synth::CableTarget target) const {
	const int32_t key = PatchCableSet::getParamId(target, source);
	for (int32_t c = 0; c < cables_.count(); c++) {
		if (cables_.key(c) == key) {
			return static_cast<uint8_t>(c);
		}
	}
	return 255;
}

const ExpressionParamSet* SoundPlayer::expression() const {
	ParamManagerForTimeline* manager = sources_.playing().manager;
	return manager != nullptr ? manager->getExpressionParamSet() : nullptr;
}

bool SoundPlayer::contains_something(int32_t p, uint32_t neutral) const {
	return patched_.automated(p) || static_cast<uint32_t>(patched_.value(p)) != neutral;
}

void SoundPlayer::sourceGone(const ParamCollection& /*collection*/) {
	unbind();
}

bool SoundPlayer::has_automation() {
	return sets_automated({&unpatched_, &patched_, &cables_, &arp_});
}

std::optional<int32_t> SoundPlayer::advance(const Advance& advance) {
	return advance_sets(schedule_, advance, {&unpatched_, &patched_, &cables_, &arp_});
}

void SoundPlayer::schedule_now(const ParamCollection& collection) {
	with_set(collection, [](PlayedSetCore& set) { set.schedule_now(); }, unpatched_, patched_, cables_, arp_);
}

void SoundPlayer::pingponged(const ParamCollection& collection) {
	with_set(collection, [](PlayedSetCore& set) { set.reverse_interpolations(); }, unpatched_, patched_, cables_, arp_);
}

void SoundPlayer::apply(const PlayerCommand& command) {
	with_set(
	    *command.collection, [&](PlayedSetCore& set) { apply_to(set, command); }, unpatched_, patched_, cables_, arp_);
}

void SoundPlayer::sought(const ParamCollection& collection, int32_t key, const lane_play::Context& where) {
	with_set(
	    collection,
	    [&](PlayedSetCore& set) {
		    if (const int32_t slot = set.slot_of(key); slot >= 0) {
			    const int32_t before = set.value(slot);
			    (void)lane_play::seek(set.source().lane(key), set.state(slot), where);
			    set.set_synced(slot);
			    set.report(slot, before);
		    }
	    },
	    unpatched_, patched_, cables_, arp_);
}

void SoundPlayer::grabbed(const ParamCollection& collection, int32_t key, int32_t pos, int32_t length) {
	with_set(
	    collection,
	    [&](PlayedSetCore& set) {
		    if (const int32_t slot = set.slot_of(key); slot >= 0) {
			    const int32_t before = set.value(slot);
			    (void)lane_play::grab(set.source().lane(key), set.state(slot), pos, length);
			    set.report(slot, before);
		    }
	    },
	    unpatched_, patched_, cables_, arp_);
}

std::optional<int32_t> SoundPlayer::played(const ParamCollection& collection, int32_t key) const {
	const lane_play::PlayState* cursor = cursor_in(collection, key, unpatched_, patched_, cables_, arp_);
	return cursor != nullptr ? std::optional{cursor->value} : std::nullopt;
}

bool SoundPlayer::overriding(const ParamCollection& collection, int32_t key) const {
	const lane_play::PlayState* cursor = cursor_in(collection, key, unpatched_, patched_, cables_, arp_);
	return cursor != nullptr && cursor->overriding != 0;
}

void SoundPlayer::tick_samples(int32_t samples) {
	const int32_t inverse = playbackHandler.getTimePerInternalTickInverse();
	tick_samples_of(unpatched_, samples, inverse);
	tick_samples_of(patched_, samples, inverse);
	tick_samples_of(cables_, samples, inverse);
	tick_samples_of(arp_, samples, inverse);
}

bool SoundPlayer::plays(const ParamManager& manager) const {
	// By the set it reads, not the manager's address: a row's manager moves with the row (a row added, deleted or
	// moved), its collections do not
	return bound()
	       && sources_.playing().unpatched.collection() == const_cast<ParamManager&>(manager).getUnpatchedParamSet();
}

TrackPlayer::TrackPlayer(Output& owner) : owner_(&owner) {
	unpatched_.listen(this, SetKind::UNPATCHED);
	arp_.listen(this, SetKind::ARP);
}

void TrackPlayer::changed(SetKind kind, int32_t key, int32_t old_value, int32_t new_value) {

#if ALPHA_OR_BETA_VERSION
	playerReactions++;
#endif
	// A kit's own FX and arp and an audio track's chain react to nothing but the view
	(void)kind;
	(void)key;
	(void)old_value;
	(void)new_value;
	if (ParamManagerForTimeline* manager = sources_.playing().manager) {
		manager->tellViewPlayedValueChanged();
	}
}

TrackPlayer::~TrackPlayer() {
	unbind();
}

void TrackPlayer::bind(const Bound<TrackSources>& sources, const Position& at) {
	unbind();
	sources_ = sources;
	schedule_ = {.at = at}; // a new bind looks at its sets at the next advance
	const TrackSources& playing = sources_.playing();
	bind_params(unpatched_, playing.unpatched, at, true);
	bind_params(arp_, playing.arp, at, false);
	mark(sources_.track, this, this);
	mark(sources_.clip, this, this);
	poison();
}

void TrackPlayer::poison() const {
#ifdef DELUGE_HOST
	unpatched_.poison_cursors();
	arp_.poison_cursors();
#endif
}

void TrackPlayer::unbind() {
	note_played_to({&unpatched_, &arp_}, schedule_.at);
	mark(sources_.track, nullptr, this);
	mark(sources_.clip, nullptr, this);
	sources_ = {};
	unpatched_.unbind();
	arp_.unbind();
}

bool TrackPlayer::bound_to(const ParamCollection& collection) const {
	return reads(sources_.track, collection) || reads(sources_.clip, collection);
}

void TrackPlayer::follow(const Position& at) {
	unpatched_.follow(at);
	arp_.follow(at);
}

const ExpressionParamSet* TrackPlayer::expression() const {
	ParamManagerForTimeline* manager = sources_.playing().manager;
	return manager != nullptr ? manager->getExpressionParamSet() : nullptr;
}

arp::Values TrackPlayer::arp_values() const {
	return values_of(arp_);
}

int32_t TrackPlayer::keep(const Kept& kept) {
	return unpatched_.keep_from(kept.unpatched) + arp_.keep_from(kept.arp);
}

void SoundPlayer::repoint(ParamManagerForTimeline* manager) {
	(sources_.clip.unpatched.bound() ? sources_.clip : sources_.track).manager = manager;
}

void TrackPlayer::repoint(ParamManagerForTimeline* manager) {
	(sources_.clip.unpatched.bound() ? sources_.clip : sources_.track).manager = manager;
}

void TrackPlayer::sourceGone(const ParamCollection& /*collection*/) {
	unbind();
}

bool TrackPlayer::has_automation() {
	return sets_automated({&unpatched_, &arp_});
}

std::optional<int32_t> TrackPlayer::advance(const Advance& advance) {
	return advance_sets(schedule_, advance, {&unpatched_, &arp_});
}

void TrackPlayer::schedule_now(const ParamCollection& collection) {
	with_set(collection, [](PlayedSetCore& set) { set.schedule_now(); }, unpatched_, arp_);
}

void TrackPlayer::pingponged(const ParamCollection& collection) {
	with_set(collection, [](PlayedSetCore& set) { set.reverse_interpolations(); }, unpatched_, arp_);
}

void TrackPlayer::apply(const PlayerCommand& command) {
	with_set(*command.collection, [&](PlayedSetCore& set) { apply_to(set, command); }, unpatched_, arp_);
}

void TrackPlayer::sought(const ParamCollection& collection, int32_t key, const lane_play::Context& where) {
	with_set(
	    collection,
	    [&](PlayedSetCore& set) {
		    if (const int32_t slot = set.slot_of(key); slot >= 0) {
			    const int32_t before = set.value(slot);
			    (void)lane_play::seek(set.source().lane(key), set.state(slot), where);
			    set.set_synced(slot);
			    set.report(slot, before);
		    }
	    },
	    unpatched_, arp_);
}

void TrackPlayer::grabbed(const ParamCollection& collection, int32_t key, int32_t pos, int32_t length) {
	with_set(
	    collection,
	    [&](PlayedSetCore& set) {
		    if (const int32_t slot = set.slot_of(key); slot >= 0) {
			    const int32_t before = set.value(slot);
			    (void)lane_play::grab(set.source().lane(key), set.state(slot), pos, length);
			    set.report(slot, before);
		    }
	    },
	    unpatched_, arp_);
}

std::optional<int32_t> TrackPlayer::played(const ParamCollection& collection, int32_t key) const {
	const lane_play::PlayState* cursor = cursor_in(collection, key, unpatched_, arp_);
	return cursor != nullptr ? std::optional{cursor->value} : std::nullopt;
}

bool TrackPlayer::overriding(const ParamCollection& collection, int32_t key) const {
	const lane_play::PlayState* cursor = cursor_in(collection, key, unpatched_, arp_);
	return cursor != nullptr && cursor->overriding != 0;
}

void TrackPlayer::tick_samples(int32_t samples) {
	const int32_t inverse = playbackHandler.getTimePerInternalTickInverse();
	tick_samples_of(unpatched_, samples, inverse);
	tick_samples_of(arp_, samples, inverse);
}

bool TrackPlayer::plays(const ParamManager& manager) const {
	// By the set it reads, not the manager's address: a row's manager moves with the row (a row added, deleted or
	// moved), its collections do not
	return bound()
	       && sources_.playing().unpatched.collection() == const_cast<ParamManager&>(manager).getUnpatchedParamSet();
}

} // namespace deluge::players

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
#include "modulation/automation/auto_param.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/cable_structure.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/compiled_routing.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_commands.h"
#include "synth/matrix/program.h"
#include <algorithm>

namespace deluge::players {

namespace {

/// Keys 0 .. count - 1: a param set's lanes are keyed by their param.
template <std::size_t N>
std::span<const int32_t> param_keys(int32_t count) {
	static constexpr auto kKeys = [] {
		std::array<int32_t, N> keys{};
		for (std::size_t i = 0; i < N; i++) {
			keys[i] = static_cast<int32_t>(i);
		}
		return keys;
	}();
	return std::span<const int32_t>{kKeys}.first(static_cast<std::size_t>(std::clamp<int32_t>(count, 0, N)));
}

int32_t count_of(const PublishedSource& source) {
	return source.bound() ? static_cast<ParamSet*>(source.collection())->getNumParams() : 0;
}

/// Which of a set's params interpolate in float (tempo).
template <std::size_t N>
std::array<bool, N> float_slots(const PublishedSource& source, int32_t count) {
	std::array<bool, N> slots{};
	if (source.bound()) {
		for (int32_t p = 0; p < count && p < static_cast<int32_t>(N); p++) {
			slots[p] = source.collection()->interpolatesWithFloat(p);
		}
	}
	return slots;
}

/// Bind @p set to @p source, a param set: a slot per param.
template <std::size_t N>
void bind_params(PlayedSet<N>& set, const PublishedSource& source, const Position& at, bool floats) {
	if (!source.bound()) {
		set.unbind();
		return;
	}
	const int32_t count = count_of(source);
	const std::array<bool, N> slots = floats ? float_slots<N>(source, count) : std::array<bool, N>{};
	set.bind(source, param_keys<N>(count), at, std::span<const bool>{slots}.first(static_cast<std::size_t>(count)));
}

/// Record @p binding on each collection of @p sources, or clear it where it is @p binding.
template <class S>
void mark(const S& sources, Binding* binding, Binding* self) {
	const auto one = [&](const PublishedSource& source) {
		if (ParamCollection* collection = source.collection()) {
			if (binding != nullptr || collection->binding() == self) {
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

arp::Values values_of(const PlayedSet<arp::kParamCount>& set) {
	arp::Values values;
	for (std::size_t i = 0; i < arp::kParamCount; i++) {
		values.words[i] = set.value(static_cast<int32_t>(i));
	}
	return values;
}

/// Step slot @p key of @p set as its manager did (see Binding::stepped).
template <std::size_t N>
void step_slot(PlayedSet<N>& set, int32_t key, const lane_play::Context& where, bool plays_published, bool copy_written,
               const lane_play::PlayState& manager) {
	const int32_t s = set.slot_of(key);
	if (s < 0) {
		return;
	}
	if (copy_written) {
		set.state(s) = manager; // the manager wrote the lane: one writer
		set.set_synced(s);
		return;
	}
	if (lane_play::step(set.source().lane(key), set.state(s), where, nullptr, plays_published).at_node) {
		set.set_synced(s);
	}
}

template <std::size_t N>
void tick_samples_of(PlayedSet<N>& set, int32_t samples, int32_t time_per_tick_inverse) {
	for (int32_t s = 0; s < set.count(); s++) {
		(void)lane_play::tick_samples(set.state(s), samples, time_per_tick_inverse);
	}
}

template <std::size_t N>
void tick_ticks_of(PlayedSet<N>& set, int32_t ticks) {
	for (int32_t s = 0; s < set.count(); s++) {
		(void)lane_play::tick_ticks(set.state(s), ticks);
	}
}

template <std::size_t N>
void adopt_of(PlayedSet<N>& set) {
	if (!set.bound()) {
		return;
	}
	const ParamCollection& collection = *set.source().collection();
	for (int32_t s = 0; s < set.count(); s++) {
		if (const AutoParam* cursor = collection.cursorFor(set.key(s))) {
			set.state(s) = cursor->play_state();
			set.set_synced(s);
		}
	}
}

template <std::size_t N>
int32_t mismatches_of(const PlayedSet<N>& set, ShadowMismatch* first, int32_t& switched) {
	if (!set.bound()) {
		return 0;
	}
	const ParamCollection& collection = *set.source().collection();
	int32_t count = 0;
	for (int32_t s = 0; s < set.count(); s++) {
		const AutoParam* cursor = collection.cursorFor(set.key(s));
		if (cursor != nullptr && cursor->getCurrentValue() != set.value(s)) {
			if (!set.synced(s)) {
				switched++;
				continue;
			}
			if (count == 0 && first != nullptr && first->collection == nullptr) {
				*first = {.collection = &collection,
				          .key = set.key(s),
				          .player = set.value(s),
				          .manager = cursor->getCurrentValue(),
				          .player_increment = set.state(s).increment_per_half_tick,
				          .manager_increment = cursor->play_state().increment_per_half_tick,
				          .player_overriding = set.state(s).overriding,
				          .manager_overriding = cursor->play_state().overriding,
				          .automated = set.automated(s)};
			}
			count++;
		}
	}
	return count;
}

/// Apply @p command to its slot of @p set.
template <std::size_t N>
void apply_to(PlayedSet<N>& set, const PlayerCommand& command) {
	const int32_t s = set.slot_of(command.key);
	if (s < 0) {
		return;
	}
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
}

template <class... Sets>
bool serves_of(const PlayerCommand& command, const Sets&... sets) {
	return ((sets.bound() && sets.source().collection() == command.collection
	         && command.collection->serial() == command.serial)
	        || ...);
}

/// The cursor of lane @p key in whichever of @p sets reads @p collection, or nullptr.
template <class... Sets>
const lane_play::PlayState* cursor_in(const ParamCollection& collection, int32_t key, const Sets&... sets) {
	const lane_play::PlayState* found = nullptr;
	(void)((sets.bound() && sets.source().collection() == &collection && sets.slot_of(key) >= 0
	            ? (found = &sets.state(sets.slot_of(key)), true)
	            : false)
	       || ...);
	return found;
}

/// Call @p fn with the set of @p sets that reads @p collection.
template <class Fn, class... Sets>
void with_set(const ParamCollection& collection, Fn fn, Sets&... sets) {
	(void)((sets.bound() && sets.source().collection() == &collection ? (fn(sets), true) : false) || ...);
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

SoundPlayer::~SoundPlayer() {
	unbind();
}

void SoundPlayer::bind(const Bound<SoundSources>& sources, const Position& at) {
	unbind();
	sources_ = sources;
	const SoundSources& playing = sources_.playing();
	bind_params(unpatched_, playing.unpatched, at, true);
	bind_params(patched_, playing.patched, at, false);
	bind_params(arp_, playing.arp, at, false);
	bind_cables(playing.cables, at);
	mark(sources_.track, this, this);
	mark(sources_.clip, this, this);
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
	if (routing_ != nullptr) {
		routing_->let_go();
	}
	routing_ = routing;
}

void SoundPlayer::unbind() {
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
		bind_cables(cables, at);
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

void SoundPlayer::stepped(const ParamCollection& collection, int32_t key, const lane_play::Context& where,
                          bool plays_published, bool copy_written, const lane_play::PlayState& manager) {
	with_set(
	    collection, [&](auto& set) { step_slot(set, key, where, plays_published, copy_written, manager); }, unpatched_,
	    patched_, cables_, arp_);
}

void SoundPlayer::ticked_ticks(const ParamCollection& collection, int32_t ticks) {
	with_set(collection, [&](auto& set) { tick_ticks_of(set, ticks); }, unpatched_, patched_, cables_, arp_);
}

bool SoundPlayer::serves(const PlayerCommand& command) const {
	return serves_of(command, unpatched_, patched_, cables_, arp_);
}

void SoundPlayer::apply(const PlayerCommand& command) {
	with_set(*command.collection, [&](auto& set) { apply_to(set, command); }, unpatched_, patched_, cables_, arp_);
}

void SoundPlayer::sought(const ParamCollection& collection, int32_t key, const lane_play::Context& where) {
	with_set(
	    collection,
	    [&](auto& set) {
		    if (const int32_t slot = set.slot_of(key); slot >= 0) {
			    (void)lane_play::seek(set.source().lane(key), set.state(slot), where);
			    set.set_synced(slot);
		    }
	    },
	    unpatched_, patched_, cables_, arp_);
}

void SoundPlayer::grabbed(const ParamCollection& collection, int32_t key, int32_t pos, int32_t length) {
	with_set(
	    collection,
	    [&](auto& set) {
		    if (const int32_t slot = set.slot_of(key); slot >= 0) {
			    (void)lane_play::grab(set.source().lane(key), set.state(slot), pos, length);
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

void SoundPlayer::adopt_cursors() {
	adopt_of(unpatched_);
	adopt_of(patched_);
	adopt_of(cables_);
	adopt_of(arp_);
}

int32_t SoundPlayer::mismatches(ShadowMismatch* first, int32_t& switched) const {
	return mismatches_of(unpatched_, first, switched) + mismatches_of(patched_, first, switched)
	       + mismatches_of(cables_, first, switched) + mismatches_of(arp_, first, switched);
}

void SoundPlayer::tick_samples(int32_t samples) {
	const int32_t inverse = playbackHandler.getTimePerInternalTickInverse();
	tick_samples_of(unpatched_, samples, inverse);
	tick_samples_of(patched_, samples, inverse);
	tick_samples_of(cables_, samples, inverse);
	tick_samples_of(arp_, samples, inverse);
}

bool SoundPlayer::plays(const ParamManager& manager) const {
	return bound() && static_cast<const ParamManager*>(sources_.playing().manager) == &manager;
}

TrackPlayer::~TrackPlayer() {
	unbind();
}

void TrackPlayer::bind(const Bound<TrackSources>& sources, const Position& at) {
	unbind();
	sources_ = sources;
	const TrackSources& playing = sources_.playing();
	bind_params(unpatched_, playing.unpatched, at, true);
	bind_params(arp_, playing.arp, at, false);
	mark(sources_.track, this, this);
	mark(sources_.clip, this, this);
}

void TrackPlayer::unbind() {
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

void TrackPlayer::sourceGone(const ParamCollection& /*collection*/) {
	unbind();
}

void TrackPlayer::stepped(const ParamCollection& collection, int32_t key, const lane_play::Context& where,
                          bool plays_published, bool copy_written, const lane_play::PlayState& manager) {
	with_set(
	    collection, [&](auto& set) { step_slot(set, key, where, plays_published, copy_written, manager); }, unpatched_,
	    arp_);
}

void TrackPlayer::ticked_ticks(const ParamCollection& collection, int32_t ticks) {
	with_set(collection, [&](auto& set) { tick_ticks_of(set, ticks); }, unpatched_, arp_);
}

bool TrackPlayer::serves(const PlayerCommand& command) const {
	return serves_of(command, unpatched_, arp_);
}

void TrackPlayer::apply(const PlayerCommand& command) {
	with_set(*command.collection, [&](auto& set) { apply_to(set, command); }, unpatched_, arp_);
}

void TrackPlayer::sought(const ParamCollection& collection, int32_t key, const lane_play::Context& where) {
	with_set(
	    collection,
	    [&](auto& set) {
		    if (const int32_t slot = set.slot_of(key); slot >= 0) {
			    (void)lane_play::seek(set.source().lane(key), set.state(slot), where);
			    set.set_synced(slot);
		    }
	    },
	    unpatched_, arp_);
}

void TrackPlayer::grabbed(const ParamCollection& collection, int32_t key, int32_t pos, int32_t length) {
	with_set(
	    collection,
	    [&](auto& set) {
		    if (const int32_t slot = set.slot_of(key); slot >= 0) {
			    (void)lane_play::grab(set.source().lane(key), set.state(slot), pos, length);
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

void TrackPlayer::adopt_cursors() {
	adopt_of(unpatched_);
	adopt_of(arp_);
}

int32_t TrackPlayer::mismatches(ShadowMismatch* first, int32_t& switched) const {
	return mismatches_of(unpatched_, first, switched) + mismatches_of(arp_, first, switched);
}

void TrackPlayer::tick_samples(int32_t samples) {
	const int32_t inverse = playbackHandler.getTimePerInternalTickInverse();
	tick_samples_of(unpatched_, samples, inverse);
	tick_samples_of(arp_, samples, inverse);
}

bool TrackPlayer::plays(const ParamManager& manager) const {
	return bound() && static_cast<const ParamManager*>(sources_.playing().manager) == &manager;
}

} // namespace deluge::players

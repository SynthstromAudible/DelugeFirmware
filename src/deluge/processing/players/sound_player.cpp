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
#include "modulation/params/arp_param_set.h"
#include "modulation/params/cable_structure.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/compiled_routing.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/engines/audio_engine.h"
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

void TrackPlayer::sourceGone(const ParamCollection& /*collection*/) {
	unbind();
}

} // namespace deluge::players

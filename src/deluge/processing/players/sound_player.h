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

#pragma once

#include "definitions_cxx.hpp"
#include "modulation/params/param.h"
#include "processing/players/binding.h"
#include "processing/players/lane_engine.h"
#include "processing/players/param_reads.h"
#include "processing/players/played_set.h"
#include "processing/players/published_source.h"
#include "processing/players/set_kind.h"
#include "project/lane_play.h"
#include "project/owner_key.h"
import std.compat;
import deluge.instruments.classic.patch;
import deluge.note_devices.arp.params;
import deluge.instruments.classic.audio.matrix;

class ParamManager;
class Sound;
class Output;
class ParamManagerForTimeline;
namespace deluge::modulation {
class CompiledRouting;
}

namespace deluge::players {

/// @brief The sets a sound plays: its unpatched, patched, cable and arp sets, the expression set beside them (which
///        its clip player plays), and their owner as the view knows it (none: an owner with no address).
struct SoundSources {
	PublishedSource unpatched;
	PublishedSource patched;
	PublishedSource cables;
	PublishedSource arp;
	PublishedSource expression;
	std::optional<project::OwnerKey> owner;
};
/// @brief The sets a track plays (a kit's own FX and arp, an audio track's): unpatched, and arp for a kit; the
///        expression set beside them, and their owner as the view knows it.
struct TrackSources {
	PublishedSource unpatched;
	PublishedSource arp;
	PublishedSource expression;
	std::optional<project::OwnerKey> owner;
};

/// @brief The track set and the clip set a player binds to: it plays the clip set when it has one, else the track set
///        (the owner's clipless set). P5-4b reads both and resolves.
template <class S>
struct Bound {
	S track;
	S clip;
	[[nodiscard]] const S& playing() const { return clip.unpatched.bound() ? clip : track; }
};

/// @brief [interaction] The sets of @p manager, a sound's (set up with patching).
[[nodiscard]] SoundSources soundSourcesOf(ParamManagerForTimeline& manager);
/// @brief [interaction] The sets of @p manager, a track's (set up unpatched).
[[nodiscard]] TrackSources trackSourcesOf(ParamManagerForTimeline& manager);

/// @brief What a sound plays — a synth's or a sound drum's — held for the render: its played values in the engine's
///        layout, stepped over the published sets it is bound to.
class SoundPlayer final : public Binding, public ParamReads, public ChangeSink {
public:
	/// @param owner The sound it plays, told of each change to a value it plays (its reactions).
	explicit SoundPlayer(Sound& owner);
	/// @brief A player no sound owns (a test's probe): it reacts to nothing.
	SoundPlayer();
	SoundPlayer(const SoundPlayer&) = delete;
	SoundPlayer& operator=(const SoundPlayer&) = delete;
	~SoundPlayer();

	/// @brief Bind to @p sources and derive every value at @p at. Overrides and latches are cleared.
	void bind(const Bound<SoundSources>& sources, const Position& at);
	/// @brief Bind to nothing: the values stay as they are.
	void unbind();
	/// @brief Whether it reads @p collection.
	[[nodiscard]] bool bound_to(const ParamCollection& collection) const;
	/// @brief Follow what the bound sets play now, after a publish or a staged swap.
	void follow(const Position& at);

	[[nodiscard]] bool bound() const { return unpatched_.bound(); }
	[[nodiscard]] int32_t unpatched(int32_t p) const override { return unpatched_.value(p); }
	[[nodiscard]] int32_t patched(int32_t p) const override { return patched_.value(p); }
	[[nodiscard]] int32_t depth(int32_t c) const override { return cables_.value(c); }
	[[nodiscard]] uint8_t usable_cables() const override;
	[[nodiscard]] note_devices::arp::params::Values arp_values() const override;
	[[nodiscard]] bool has_arp() const override { return arp_.bound(); }
	[[nodiscard]] const instruments::classic::audio::matrix::Program* program() const override;
	[[nodiscard]] const instruments::classic::audio::matrix::RoutedDestination* destination(int32_t p) const override;
	[[nodiscard]] uint32_t sources_patched(instruments::classic::audio::matrix::Scope scope) const override;
	[[nodiscard]] bool contains_something(int32_t p, uint32_t neutral) const override;
	[[nodiscard]] bool automated(int32_t p) const override { return patched_.automated(p); }
	[[nodiscard]] bool unpatched_automated(int32_t p) const override { return unpatched_.automated(p); }
	[[nodiscard]] bool unpatched_contains_something(int32_t p, uint32_t neutral) const override {
		return unpatched_.automated(p) || static_cast<uint32_t>(unpatched_.value(p)) != neutral;
	}
	[[nodiscard]] uint8_t cable_index(PatchSource source,
	                                  instruments::classic::patch::CableTarget target) const override;
	[[nodiscard]] const ExpressionParamSet* expression() const override;
	/// @brief The compiled routing of the cables it plays, held while bound.
	[[nodiscard]] const modulation::CompiledRouting* routing() const { return routing_; }
	[[nodiscard]] const Bound<SoundSources>& sources() const { return sources_; }

	void sourceGone(const ParamCollection& collection) override;
	void changed(SetKind kind, int32_t key, int32_t old_value, int32_t new_value) override;
	std::optional<int32_t> advance(const Advance& advance) override;
	[[nodiscard]] bool has_automation() override;
	void schedule_now(const ParamCollection& collection) override;
	void schedule_all_now() override { engine_.schedule_now(); }
	void pingponged(const ParamCollection& collection) override;
	void pingponged_all() override;
	void sought(const ParamCollection& collection, int32_t key, const lane_play::Context& where) override;
	void grabbed(const ParamCollection& collection, int32_t key, int32_t pos, int32_t length) override;
	[[nodiscard]] std::optional<int32_t> played(const ParamCollection& collection, int32_t key) const override;
	[[nodiscard]] bool overriding(const ParamCollection& collection, int32_t key) const override;
	/// @brief [render] Apply @p command to its lane's cursor.
	void apply(const struct PlayerCommand& command) override;
	/// @brief [render] Move each lane's interpolation on by @p samples (the block's ticks).
	void tick_samples(int32_t samples);
	/// @brief Whether it plays @p manager's sets.
	[[nodiscard]] bool plays(const ParamManager& manager) const;
	/// @brief [render] Whether the expression set it reads beside its sets is @p manager's (none where it has none).
	[[nodiscard]] bool playsExpressionOf(const ParamManager& manager) const;
	/// @brief [render] Read @p manager's expression set beside the sets it plays: one made or gone after the bind (a
	///        bend range set, a first pitch bend, a stolen manager's), its sets and values kept.
	void followExpression(ParamManager& manager);

private:
	void hold_routing(const modulation::CompiledRouting* routing);
	void bind_cables(const PublishedSource& source, const Position& at);

	Bound<SoundSources> sources_;
	PlayedSet<modulation::params::kMaxNumUnpatchedParams> unpatched_;
	PlayedSet<modulation::params::kNumParams> patched_;
	PlayedSet<kMaxNumPatchCables> cables_;
	PlayedSet<note_devices::arp::params::kParamCount> arp_;
	const modulation::CompiledRouting* routing_{};
	Sound* owner_{};
	LaneEngine engine_;
	/// The sets the engine steps, in the order a manager stepped its collections.
	[[nodiscard]] std::array<PlayedSetCore*, 4> sets() { return {&unpatched_, &patched_, &cables_, &arp_}; }
};

/// @brief What a track plays — a kit's own FX and arp, an audio track's chain — held for the render.
class TrackPlayer final : public Binding, public ParamReads, public ChangeSink {
public:
	/// @param owner The output whose chain it plays (its changes reach the view).
	explicit TrackPlayer(Output& owner);
	/// @brief A track player with no output: the song's own params (the master's chain).
	TrackPlayer();
	/// @brief [render] Each automated lane of the bound unpatched set plays the base the bind derived it with, not its
	///        automation: the song's set where its manager does not step it (outside automation mode).
	void play_automated_bases();

	TrackPlayer(const TrackPlayer&) = delete;
	TrackPlayer& operator=(const TrackPlayer&) = delete;
	~TrackPlayer();

	void bind(const Bound<TrackSources>& sources, const Position& at);
	void unbind();
	[[nodiscard]] bool bound_to(const ParamCollection& collection) const;
	void follow(const Position& at);

	[[nodiscard]] bool bound() const { return unpatched_.bound(); }
	[[nodiscard]] int32_t unpatched(int32_t p) const override { return unpatched_.value(p); }
	[[nodiscard]] int32_t patched(int32_t /*p*/) const override { return 0; }
	[[nodiscard]] int32_t depth(int32_t /*c*/) const override { return 0; }
	[[nodiscard]] uint8_t usable_cables() const override { return 0; }
	[[nodiscard]] note_devices::arp::params::Values arp_values() const override;
	[[nodiscard]] bool has_arp() const override { return arp_.bound(); }
	[[nodiscard]] const instruments::classic::audio::matrix::Program* program() const override { return nullptr; }
	[[nodiscard]] const instruments::classic::audio::matrix::RoutedDestination*
	destination(int32_t /*p*/) const override {
		return nullptr;
	}
	[[nodiscard]] uint32_t sources_patched(instruments::classic::audio::matrix::Scope /*scope*/) const override {
		return 0;
	}
	[[nodiscard]] bool contains_something(int32_t /*p*/, uint32_t /*neutral*/) const override { return false; }
	[[nodiscard]] bool automated(int32_t /*p*/) const override { return false; }
	[[nodiscard]] bool unpatched_automated(int32_t p) const override { return unpatched_.automated(p); }
	[[nodiscard]] bool unpatched_contains_something(int32_t p, uint32_t neutral) const override {
		return unpatched_.automated(p) || static_cast<uint32_t>(unpatched_.value(p)) != neutral;
	}
	[[nodiscard]] uint8_t cable_index(PatchSource /*source*/,
	                                  instruments::classic::patch::CableTarget /*target*/) const override {
		return 255;
	}
	[[nodiscard]] const ExpressionParamSet* expression() const override;
	[[nodiscard]] const Bound<TrackSources>& sources() const { return sources_; }

	void sourceGone(const ParamCollection& collection) override;
	void changed(SetKind kind, int32_t key, int32_t old_value, int32_t new_value) override;
	std::optional<int32_t> advance(const Advance& advance) override;
	[[nodiscard]] bool has_automation() override;
	void schedule_now(const ParamCollection& collection) override;
	void schedule_all_now() override { engine_.schedule_now(); }
	void pingponged(const ParamCollection& collection) override;
	void pingponged_all() override;
	void sought(const ParamCollection& collection, int32_t key, const lane_play::Context& where) override;
	void grabbed(const ParamCollection& collection, int32_t key, int32_t pos, int32_t length) override;
	[[nodiscard]] std::optional<int32_t> played(const ParamCollection& collection, int32_t key) const override;
	[[nodiscard]] bool overriding(const ParamCollection& collection, int32_t key) const override;
	/// @brief [render] Apply @p command to its lane's cursor.
	void apply(const struct PlayerCommand& command) override;
	/// @brief [render] Move each lane's interpolation on by @p samples (the block's ticks).
	void tick_samples(int32_t samples);
	/// @brief Whether it plays @p manager's sets.
	[[nodiscard]] bool plays(const ParamManager& manager) const;
	/// @brief [render] Whether the expression set it reads beside its sets is @p manager's (none where it has none).
	[[nodiscard]] bool playsExpressionOf(const ParamManager& manager) const;
	/// @brief [render] Read @p manager's expression set beside the sets it plays: one made or gone after the bind (a
	///        bend range set, a first pitch bend, a stolen manager's), its sets and values kept.
	void followExpression(ParamManager& manager);

	/// @brief Its played values, kept across a rebind.
	struct Kept {
		Cursors<modulation::params::kMaxNumUnpatchedParams> unpatched;
		Cursors<note_devices::arp::params::kParamCount> arp;
	};
	[[nodiscard]] Kept kept() const { return {unpatched_.cursors(), arp_.cursors()}; }
	/// @brief [render] After a rebind that must not change what plays (the audio take loop's next take): each lane
	///        plays on with the cursor it had in @p kept.
	/// @return How many lanes the rebind had given another value.
	int32_t keep(const Kept& kept);

private:
	Output* owner_{};
	Bound<TrackSources> sources_;
	PlayedSet<modulation::params::kMaxNumUnpatchedParams> unpatched_;
	PlayedSet<note_devices::arp::params::kParamCount> arp_;
	LaneEngine engine_;
	/// The sets the engine steps, in the order a manager stepped its collections.
	[[nodiscard]] std::array<PlayedSetCore*, 2> sets() { return {&unpatched_, &arp_}; }
};

} // namespace deluge::players

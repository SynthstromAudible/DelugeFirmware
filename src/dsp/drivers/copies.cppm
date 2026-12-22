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
/// @brief detail::Copies<K, N>: the per-lane coefficients, state and mode that Poly and Bank share.
export module deluge.dsp.drivers:copies;

import std.compat;
import deluge.dsp.core;
import deluge.base.contract;
import :poly_kernel;

namespace deluge::dsp::detail {

/// @brief N lanes of @p K's packed coefficients and state, with the lane-wise configure, reset and state access.
/// @details Configure and set_mode set the one mode every lane runs; configure asserts that a lane's mode matches it
/// once any lane is configured. Poly re-declares configure to un-park the lane. `configured_` is never cleared, so the
/// mode stays the last one set. The members of K's Coefficients that are not fields (its mode; a chain's mode and each
/// part's) are shared by every lane: they are kept from the last configure, so an event on a lane sees them as a
/// Mono configured alike does.
template <poly_kernel K, std::size_t N>
class Copies {
public:
	/// @brief Sets lane @p lane from @p settings. Its mode must be the lanes' mode once any lane is configured.
	void configure(std::size_t lane, const K::Settings& settings) {
		deluge::contract::audit(lane < N);
		const typename K::Coefficients c = K::coefficients(settings);
		if constexpr (has_modes<K>) {
			deluge::contract::audit(!configured_ || c.mode == coefficients_.mode);
			coefficients_.mode = c.mode;
		}
		set_lane(coefficients_, lane, c);
		shared_ = c;
		configured_ = true;
	}
	/// @brief Every lane's mode, from the next block. A moded kernel only. For a chain this is the mode it dispatches
	/// on; each part's own mode, which only an event reads, stays the last configured.
	void set_mode(const auto& mode)
	requires has_modes<K>
	{
		coefficients_.mode = mode;
		shared_.mode = mode;
	}
	/// @brief Lane @p lane's state to K's reset state: State{}, or whatever K's `static void reset(State&)` quirk sets
	/// when K declares one, as Mono::reset.
	void reset(std::size_t lane) {
		deluge::contract::audit(lane < N);
		reset_lane(state_, lane);
	}

	/// @brief Runs the event @p Event on lane @p lane alone: that lane's scalar state (and coefficients, when the event
	/// takes them) are read out, the event runs on them as it does on a Mono, and the state is written back. The
	/// coefficients are the lane's fields over the shared members that are not fields, every mode included.
	/// @tparam Event A function as Mono::on accepts.
	/// @param lane The lane the event addresses.
	/// @param args The event's own arguments.
	/// @return What @p Event returns, by value.
	template <auto Event, typename... A>
	decltype(auto) on(std::size_t lane, A&&... args) {
		deluge::contract::audit(lane < N);
		typename K::State s = get_lane<typename K::State>(this->packed_state(), lane);
		const typename K::Coefficients c = get_lane(this->coefficients(), lane, shared_);
		using Result = decltype(detail::run_event<K, Event>(c, s, std::forward<A>(args)...));
		if constexpr (runs_kernel<K>) { // its State is large, and nothing else has it: no copy
			if constexpr (std::is_void_v<Result>) {
				detail::run_event<K, Event>(c, s, std::forward<A>(args)...);
				set_lane(state_, lane, s);
				return;
			}
			else {
				std::remove_cvref_t<Result> result = detail::run_event<K, Event>(c, s, std::forward<A>(args)...);
				set_lane(state_, lane, s);
				return result;
			}
		}
		PackedState packed = this->packed_state();
		if constexpr (std::is_void_v<Result>) {
			detail::run_event<K, Event>(c, s, std::forward<A>(args)...);
			set_lane(packed, lane, s);
			this->set_packed_state(packed);
		}
		else {
			std::remove_cvref_t<Result> result = detail::run_event<K, Event>(c, s, std::forward<A>(args)...);
			set_lane(packed, lane, s);
			this->set_packed_state(packed);
			return result;
		}
	}
	/// @brief Lane @p lane's state.
	[[nodiscard]] K::State state(std::size_t lane) const {
		deluge::contract::audit(lane < N);
		return get_lane<typename K::State>(state_, lane);
	}

protected:
	using PackedCoefficients = K::template CoefficientsT<Pack<f32, N>>;
	using PackedState = K::template StateT<Pack<f32, N>>;
	using PackedBlock = kernel_block_over_t<K, Pack<f32, N>>; ///< K's per-block values over the lanes.

	/// @brief Whether a block steps the packed coefficients and state where they are kept, with the Block in member
	/// scratch: for a K declaring `kStateInPlace`, or one whose packed coefficients, state and Block pass 2 KB, far too
	/// large for registers, where a copy only adds its load and store and its stack (a 64-mode bank's are 13 KB, 14.6
	/// KB of stack copied). The float voices (1.1–1.3 KB at four lanes) and the string (0.7 KB) stay on the copies.
	static constexpr bool kStepsInPlace =
	    state_in_place_v<K> || (sizeof(PackedCoefficients) + sizeof(PackedState) + sizeof(PackedBlock) > 2048);

	/// @brief One block's working set: prepares the Block for @p n samples, then calls
	/// `body(const PackedCoefficients&, PackedState&, const PackedBlock&)`. A small K's coefficients and state are
	/// local copies (kept in registers through the loop, the state written back after), a large K's the members
	/// themselves (@ref kStepsInPlace).
	template <class Body>
	[[gnu::always_inline]] void with_block(std::size_t n, Body body) {
		if constexpr (kStepsInPlace) {
			kernel_ops::prepare_block_into<K>(coefficients_, state_, n, block_);
			body(static_cast<const PackedCoefficients&>(coefficients_), state_,
			     static_cast<const PackedBlock&>(block_));
		}
		else {
			const PackedCoefficients c = coefficients_;
			PackedState s = state_;
			const PackedBlock block = kernel_ops::prepare_block<K>(c, s, n);
			body(c, s, block);
			state_ = s;
		}
	}

	/// @brief One block of @p n samples, as spans: `body(c, s, block, i, end)` steps samples @p i to `end`, advancing
	/// @p i; then `finish(s)` runs on the state the block leaves.
	/// @details A kernel with runs (@ref runs_kernel) is split at the least run of its lanes: the hooks work on the
	/// member state, each run's loop on a copy of what its step touches, which has no address anything else could
	/// write through, so it stays in registers. Any other K takes one span, through @ref with_block.
	template <class Body, class Finish>
	[[gnu::always_inline]] void with_spans(std::size_t n, Body body, Finish finish) {
		if constexpr (runs_kernel<K>) {
			const PackedCoefficients c = coefficients_;
			const PackedBlock block = kernel_ops::prepare_block<K>(c, state_, n);
			std::size_t i = 0;
			while (i < n) {
				const std::size_t m = kernel_ops::run_length<K>(c, state_, n - i);
				kernel_ops::prepare_run<K>(c, state_, m);
				PackedState looped = looped_state(state_);
				body(c, looped, block, i, i + m);
				copy_stepped(state_, looped);
			}
			finish(state_);
		}
		else {
			with_block(n, [&](const PackedCoefficients& c, PackedState& s, const PackedBlock& block) {
				std::size_t i = 0;
				body(c, s, block, i, n);
				finish(s);
			});
		}
	}

	/// @brief Every lane's coefficients; their mode is the mode every lane runs.
	[[nodiscard]] const PackedCoefficients& coefficients() const { return coefficients_; }
	/// @brief Every lane's state.
	[[nodiscard]] const PackedState& packed_state() const { return state_; }
	/// @brief Every lane's state, in place: what a kernel's runs work on.
	[[nodiscard]] PackedState& kept_state() { return state_; }
	/// @brief Stores @p s as every lane's state.
	void set_packed_state(const PackedState& s) { state_ = s; }
	/// @brief Lane @p lane's coefficient fields to K's `Coefficients{}`; the shared members (the mode) are untouched.
	void clear_lane_coefficients(std::size_t lane) {
		deluge::contract::audit(lane < N);
		set_lane(coefficients_, lane, typename K::Coefficients{});
	}
	/// @brief Lane @p lane of @p s to K's reset state, through the one reset rule (detail::reset_state), so a reset
	/// quirk runs on the lane as on a Mono.
	static void reset_lane(PackedState& s, std::size_t lane) {
		auto scalar = get_lane<typename K::State>(s, lane);
		reset_state<K>(scalar);
		set_lane(s, lane, scalar);
	}

private:
	PackedCoefficients coefficients_{}; ///< Every lane's coefficients; the shared mode.
	PackedState state_{};               ///< Every lane's state.
	/// The Block of a K that steps in place, kept here rather than on the stack; unused otherwise.
	[[no_unique_address]] std::conditional_t<kStepsInPlace, PackedBlock, EmptyBlock> block_{};
	/// @brief The last configured lane's scalar coefficients, with the mode set_mode set: their members that are not
	/// fields are every lane's. Their fields are not read.
	K::Coefficients shared_{};
	bool configured_ = false; ///< Whether any lane has been configured since construction.
};

} // namespace deluge::dsp::detail

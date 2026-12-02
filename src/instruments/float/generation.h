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

#include "instruments/float/engine_row.h"
#include "instruments/float/notes.h"
#include "instruments/float/state.h"
#include "plugin/instrument.h"
#include "synth/pool/voice_pool.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <type_traits>
#include <variant>

/// @file
/// @brief A generation of the float instrument: a state with what it holds (its layers' pools and leases), built on
/// the interaction tier, played on the audio tier, retired after the block that replaced it, freed on the
/// interaction tier.
namespace deluge::instruments::fp {

/// @brief The params' values the audio tier reads.
struct LayerValues {
	std::array<std::array<float, kMaxRowParams>, kMaxLayers> row{}; ///< Each layer's row params, by id.
	std::array<float, kMaxLayers> level{};                          ///< Each layer's level, 0 to 1.
	std::array<float, kMaxLayers> pan{};                            ///< Each layer's pan, −1 to 1.
};

/// @brief Where a generation is in its life.
enum class Phase : uint8_t {
	FREE,    ///< Holds nothing.
	BUILT,   ///< Built and handed over; not yet taken.
	CURRENT, ///< Playing.
	FADING,  ///< Replaced at this block's edge: renders it faded.
	RETIRED, ///< Done: the interaction tier frees it.
};

/// @brief What a cull reads of one voice: its first part's.
struct VoiceFacts {
	uint32_t voice = 0;    ///< The pool's id for it.
	uint32_t order = 0;    ///< When its note started (the host's voice clock).
	bool released = false; ///< Its note is off.
	bool leaving = false;  ///< Stolen, culled or choked: fading out.
};

/// @brief A row's pool in a layer, with the Shared it was last given.
template <class R>
struct RowPool {
	using Row = R;
	using Pool = synth::fp::VoicePool<typename R::Chain>;
	static_assert(std::same_as<typename R::Blocks, typename Pool::Blocks>);
	static_assert(std::same_as<typename R::Shared, typename Pool::Shared>);
	Pool* pool = nullptr;
	R::Shared shared{};
};

/// @brief Calls `f.template operator()<R>()` for the row at @p index of Rows.
template <class... Rows, class F>
void with_row(std::size_t index, const F& f) {
	std::size_t i = 0;
	std::ignore = ((i++ == index ? (f.template operator()<Rows>(), true) : false) || ...);
}

/// @brief One layer's pool in a generation.
template <class... Rows>
struct LayerRun {
	std::variant<std::monostate, RowPool<Rows>...> pool{};
	void* memory = nullptr;   ///< The pool's allocation; null when handed on from an older generation's.
	uint8_t polyphony = 0;    ///< The pool's capacity.
	bool handed_on = false;   ///< A newer generation plays this pool: this one must not fade or free it.
	bool row_changed = false; ///< Its row differs from the layer's before it: its values reset at the switch.
	bool dirty = false;       ///< A param its Shared holds changed.
	/// The generation's leases on each oscillator's table, and the views last read through them (audio tier).
	std::array<plugin::ResourceHandle, 2> leases{plugin::kNoResource, plugin::kNoResource};
	std::array<const void*, 2> views{};

	/// @brief `f(pool)` on the pool, if any.
	template <class F>
	void with_pool(const F& f) {
		std::visit(
		    [&]<class P>(P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    f(*p.pool);
			    }
		    },
		    pool);
	}
	/// @return The pool's address (a note's key for it), or null.
	[[nodiscard]] const void* pool_address() const {
		return std::visit(
		    []<class P>(const P& p) -> const void* {
			    if constexpr (std::same_as<P, std::monostate>) {
				    return nullptr;
			    }
			    else {
				    return p.pool;
			    }
		    },
		    pool);
	}
	/// @return Its live parts.
	[[nodiscard]] std::size_t live_parts() const {
		return std::visit(
		    []<class P>(const P& p) -> std::size_t {
			    if constexpr (std::same_as<P, std::monostate>) {
				    return 0;
			    }
			    else {
				    return p.pool->live_parts();
			    }
		    },
		    pool);
	}
	/// @return One part more's cycles per sample.
	[[nodiscard]] float marginal_cost() const {
		return std::visit(
		    []<class P>(const P& p) -> float {
			    if constexpr (std::same_as<P, std::monostate>) {
				    return 0.f;
			    }
			    else {
				    return p.pool->marginal_cost(1);
			    }
		    },
		    pool);
	}
	/// @brief `f(facts)` for each of its voices, once.
	template <class F>
	void for_each_voice(const F& f) const {
		std::visit(
		    [&]<class P>(const P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    std::array<uint32_t, kMaxPolyphony> seen{};
				    std::size_t count = 0;
				    p.pool->for_each_part([&](std::size_t /*slot*/, const auto& part) {
					    if (std::find(seen.begin(), seen.begin() + count, part.voice) != seen.begin() + count
					        || count == seen.size()) {
						    return;
					    }
					    seen[count++] = part.voice;
					    f(VoiceFacts{.voice = part.voice,
					                 .order = part.order,
					                 .released = part.released,
					                 .leaving = part.leaving});
				    });
			    }
		    },
		    pool);
	}
	/// @brief Every voice fades over the next block.
	void fade_all() {
		with_pool([](auto& p) {
			std::array<uint32_t, kMaxPolyphony> voices{};
			std::size_t count = 0;
			p.for_each_part([&](std::size_t /*slot*/, const auto& part) {
				if (count < voices.size()
				    && std::find(voices.begin(), voices.begin() + count, part.voice) == voices.begin() + count) {
					voices[count++] = part.voice;
				}
			});
			for (std::size_t i = 0; i < count; ++i) {
				p.fade(voices[i]);
			}
		});
	}
	/// @brief Notes a param change: one its Shared holds marks it dirty.
	void mark_param(plugin::ParamId local) {
		std::visit(
		    [&]<class P>(const P& /*p*/) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    dirty = dirty || P::Row::shared_param(local);
			    }
		    },
		    pool);
	}
	/// @brief Rebuilds and sets the pool's Shared from @p layer's sound and @p values (audio tier).
	template <class Layer>
	void rebuild_shared(const Layer& layer, std::span<const float> values, const RowContext& context) {
		std::visit(
		    [&]<class P>(P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    using R = P::Row;
				    p.shared = R::shared_for(std::get<typename R::Sound>(layer.engine), values, context);
				    p.pool->set_shared(p.shared);
			    }
		    },
		    pool);
		dirty = false;
	}
	template <class Layer>
	void rebuild_if_dirty(const Layer& layer, std::span<const float> values, const RowContext& context) {
		if (dirty) {
			rebuild_shared(layer, values, context);
		}
	}
	/// @brief Renders a block and mixes it into @p left and @p right by @p gains.
	void render(uint32_t n, std::span<const float> values, const RowContext& context, const NoteMap& notes,
	            std::span<const synth::fp::StereoGain> gains, std::span<float> left, std::span<float> right) {
		std::visit(
		    [&]<class P>(P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    using R = P::Row;
				    p.pool->render(n, [&](const P::Pool::Part& part, P::Pool::Blocks& blocks) {
					    PartInput input{.on = part.on};
					    if (const Note* note = notes.find(p.pool, part.voice)) {
						    input.tuning = note->tuning;
						    input.brightness = note->brightness;
						    input.pressure = note->pressure;
					    }
					    R::controls(p.shared, values, input, context, blocks);
				    });
				    p.pool->mix(n, gains.first(p.pool->capacity()), left, right);
			    }
		    },
		    pool);
	}
	/// @brief `f(pool address, voice)` for each voice the last render retired.
	template <class F>
	void for_each_retired(const F& f) const {
		std::visit(
		    [&]<class P>(const P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    for (const uint32_t v : p.pool->retired_voices()) {
					    f(static_cast<const void*>(p.pool), v);
				    }
			    }
		    },
		    pool);
	}
};

/// @brief A state with its layers' pools.
template <class... Rows>
struct Generation {
	State<Rows...> state{};
	std::array<LayerRun<Rows...>, kMaxLayers> layers{};
	std::size_t layer_count = 0;
	std::atomic<Phase> phase{Phase::FREE};

	/// @brief Builds this generation for @p s (interaction tier): each layer keeps @p from's pool where its row and
	/// polyphony are unchanged (marking @p from's handed on), else gets a new pool from @p host.
	/// @return false, with nothing kept or allocated, when memory runs out.
	template <class H>
	bool build(const State<Rows...>& s, Generation* from, H& host, const RowContext& /*context*/) {
		state = s;
		layer_count = std::clamp<std::size_t>(s.layer_count, 1, kMaxLayers);
		std::array<bool, kMaxLayers> took{};
		for (std::size_t l = 0; l < layer_count; ++l) {
			const auto& layer = s.layers[l];
			const std::size_t row = layer.engine.index();
			const uint8_t polyphony = std::clamp<uint8_t>(layer.polyphony, 1, kMaxPolyphony);
			const bool same_row = from != nullptr && l < from->layer_count && from->layers[l].pool.index() == row + 1;
			if (same_row && from->layers[l].polyphony == polyphony) {
				layers[l] = from->layers[l];
				layers[l].handed_on = false;
				layers[l].row_changed = false;
				layers[l].leases = {plugin::kNoResource, plugin::kNoResource};
				layers[l].views = {};
				from->layers[l].handed_on = true;
				took[l] = true;
				lease(l, host);
				continue;
			}
			bool made = false;
			with_row<Rows...>(row, [&]<class R> { made = make_pool<R>(l, layer, polyphony, host); });
			if (!made) {
				for (std::size_t k = 0; k < l; ++k) {
					if (took[k]) {
						from->layers[k].handed_on = false;
						for (const plugin::ResourceHandle h : layers[k].leases) {
							if (h != plugin::kNoResource) {
								host.release(h);
							}
						}
						layers[k] = {};
					}
				}
				free(host);
				return false;
			}
			layers[l].row_changed = !same_row;
			lease(l, host);
		}
		return true;
	}

	/// @brief Reads each layer's leased tables into its sound (audio tier); a layer whose view changed is marked dirty,
	/// so its Shared is rebuilt before it renders.
	template <class H>
	void read_tables(const H& host) {
		for (std::size_t l = 0; l < layer_count; ++l) {
			LayerRun<Rows...>& run = layers[l];
			for (std::size_t k = 0; k < run.leases.size(); ++k) {
				if (run.leases[k] == plugin::kNoResource) {
					continue;
				}
				const void* view = host.view(run.leases[k]);
				if (view == run.views[k]) {
					continue;
				}
				run.views[k] = view;
				with_row<Rows...>(state.layers[l].engine.index(), [&]<class R> {
					R::set_table(std::get<typename R::Sound>(state.layers[l].engine), k, view);
				});
				run.dirty = true;
			}
		}
	}

	/// @brief Frees the pools this generation owns (interaction tier) and empties it.
	template <class H>
	void free(H& host) {
		for (LayerRun<Rows...>& run : layers) {
			if (!run.handed_on && run.memory != nullptr) {
				host.free(run.memory);
			}
			for (const plugin::ResourceHandle h : run.leases) {
				if (h != plugin::kNoResource) {
					host.release(h);
				}
			}
			run = {};
		}
		layer_count = 0;
		phase.store(Phase::FREE, std::memory_order_relaxed);
	}

	/// @return The live parts of every pool it plays.
	[[nodiscard]] std::size_t live_parts() const {
		std::size_t n = 0;
		for (std::size_t l = 0; l < layer_count; ++l) {
			n += layers[l].live_parts();
		}
		return n;
	}

private:
	/// Leases layer @p l's tables: each oscillator its row reads one for, by the layer's path for it; the sound reads
	/// none until the view arrives.
	template <class H>
	void lease(std::size_t l, H& host) {
		auto& layer = state.layers[l];
		with_row<Rows...>(layer.engine.index(), [&]<class R> {
			auto& sound = std::get<typename R::Sound>(layer.engine);
			for (std::size_t k = 0; k < layers[l].leases.size(); ++k) {
				R::set_table(sound, k, nullptr);
				if (R::reads_table(sound, k) && !layer.wavetables[k].empty()) {
					layers[l].leases[k] =
					    host.request(plugin::ResourceKind::FLOAT_WAVETABLE, layer.wavetables[k].view());
				}
			}
		});
	}

	template <class R, class Layer, class H>
	bool make_pool(std::size_t l, const Layer& layer, uint8_t polyphony, H& host) {
		using Pool = RowPool<R>::Pool;
		constexpr std::size_t kAlign = std::max(alignof(Pool), Pool::kStorageAlign);
		constexpr std::size_t kHead = (sizeof(Pool) + kAlign - 1) / kAlign * kAlign;
		const std::size_t bytes = kHead + Pool::storage_bytes(polyphony);
		void* memory = host.allocate(bytes, kAlign, plugin::Placement::FAST);
		if (memory == nullptr) {
			return false;
		}
		auto* base = static_cast<std::byte*>(memory);
		const auto& sound = std::get<typename R::Sound>(layer.engine);
		// The allocation is raw bytes from the host: the pool object is made at its head, its storage after.
		Pool* pool = std::construct_at(static_cast<Pool*>(memory), std::span<std::byte>{base + kHead, bytes - kHead},
		                               polyphony, R::costs_for(sound));
		layers[l] = {};
		layers[l].pool = RowPool<R>{.pool = pool, .shared = {}};
		layers[l].memory = memory;
		layers[l].polyphony = polyphony;
		return true;
	}
};

} // namespace deluge::instruments::fp

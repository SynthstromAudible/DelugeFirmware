#pragma once

/// @file
/// @brief Where a write's record changes are noted: a transaction's sinks (deluge.project.transaction), or nowhere
///        (kUnrecorded). A writer that reaches several stores takes one and gives each store it writes that store's
///        sink (Recorder::sink).

#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "project/unrecorded.h"

import std.compat;

namespace deluge::project {

class Song;

namespace capture_detail {

template <class List>
struct SinkTuple;
template <class... S>
struct SinkTuple<StoreList<S...>> {
	using type = std::tuple<typename S::Noted...>;
};

} // namespace capture_detail

/// @brief One sink per captured store, in CapturedStores order: what a write of that store notes into.
using Sinks = capture_detail::SinkTuple<CapturedStores>::type;

/// @brief A set of the captured stores.
class StoreSet {
public:
	constexpr StoreSet() noexcept = default;

	/// @return The set of stores @p S.
	template <capture_store... S>
	[[nodiscard]] static constexpr StoreSet of() noexcept {
		return StoreSet{((1U << capture_detail::IndexOf<S, CapturedStores>::value) | ... | 0U)};
	}
	/// @return Every captured store.
	[[nodiscard]] static constexpr StoreSet all() noexcept { return StoreSet{~0U}; }

	/// @return Whether store @p S is in the set.
	template <capture_store S>
	[[nodiscard]] constexpr bool contains() const noexcept {
		return (bits_ & (1U << capture_detail::IndexOf<S, CapturedStores>::value)) != 0;
	}
	[[nodiscard]] constexpr StoreSet operator|(StoreSet other) const noexcept { return StoreSet{bits_ | other.bits_}; }
	/// @return The set without the stores of @p other.
	[[nodiscard]] constexpr StoreSet without(StoreSet other) const noexcept { return StoreSet{bits_ & ~other.bits_}; }
	[[nodiscard]] constexpr bool operator==(const StoreSet&) const noexcept = default;

private:
	constexpr explicit StoreSet(uint32_t bits) noexcept : bits_{bits} {}

	uint32_t bits_{0};
};

/// @brief Where a write's record changes are noted. Made from a transaction (which converts to one) or from
/// kUnrecorded;
///        a write to any model but the transaction's is noted nowhere.
class Recorder {
public:
	/// @brief Notes nowhere.
	constexpr Recorder(Unrecorded /*unrecorded*/) noexcept {} // NOLINT(*-explicit-constructor): kUnrecorded

	/// @brief Notes each write to @p model into its store's sink of @p sinks.
	Recorder(const Sinks& sinks, const Song& model) noexcept : sinks_{&sinks}, model_{&model} {}

	/// @brief Notes each write to @p model of a store in @p quiet nowhere, and counts it as no unheld edit: the stores
	///        of a step that undoes their writes by records of its own, or keeps none of them. A write of any other
	///        store is noted nowhere, as with kUnrecorded.
	[[nodiscard]] static Recorder shielding(const Song& model, StoreSet quiet) noexcept {
		Recorder recorder{kUnrecorded};
		recorder.model_ = &model;
		recorder.quiet_ = quiet;
		return recorder;
	}

	/// @return This recorder, its writes of the stores in @p quiet noted nowhere and counted as no unheld edit
	///         (shielding()).
	[[nodiscard]] Recorder quieting(StoreSet quiet) const noexcept {
		Recorder recorder = *this;
		recorder.quiet_ = quiet_ | quiet;
		return recorder;
	}

	/// @brief Notes each write into the hook its store has installed (S::on_noted), as a write given no recorder does.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] static Recorder installed() noexcept {
		Recorder recorder{kUnrecorded};
		recorder.installed_ = true;
		return recorder;
	}

	/// @return What a write of store @p S to @p target notes into: none (the store's notes-nothing value) where
	///         @p target is not the model this recorder notes.
	template <capture_store S>
	[[nodiscard]] S::Noted sink(const Song& target) const noexcept {
		if (installed_) {
			auto& song = const_cast<Song&>(target); // NOLINT(cppcoreguidelines-pro-type-const-cast): read, put back
			const typename S::Noted hook = S::on_noted(song, typename S::Noted{});
			(void)S::on_noted(song, hook);
			return hook;
		}
		if (model_ != &target) {
			return typename S::Noted{};
		}
		if (quiet_.contains<S>()) {
			typename S::Noted noted{.note = &ignore<S>};
			if constexpr (requires { noted.wants; }) {
				noted.wants = &wants_none<S>;
			}
			return noted;
		}
		return sinks_ != nullptr ? std::get<capture_detail::IndexOf<S, CapturedStores>::value>(*sinks_)
		                         : typename S::Noted{};
	}

private:
	template <class S>
	static void ignore(const S::Key& /*key*/, const Shared<typename S::Record>& /*before*/, void* /*context*/) {}
	template <class S>
	static bool wants_none(const S::Key& /*key*/, void* /*context*/) {
		return false;
	}

	const Sinks* sinks_{nullptr};
	const Song* model_{nullptr};
	StoreSet quiet_;
	bool installed_{false};
};

} // namespace deluge::project

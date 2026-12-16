#pragma once

#include "definitions_cxx.hpp"
#include "modulation/patch/polarity.h"
#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <span>

// UNIPOLAR is 0 and BIPOLAR 1, which the table keeps in one bit (mod_controllable_audio_presets.cpp checks).

// A preset has at most kMaxNumPatchCables. New routes absent from that preset
// have a zero baseline. Nonzero entries never move. Before reusing a zero slot,
// the owner detaches its bindings in live and backed-up parameter managers.
struct PatchCablePresetValues {
	struct Entry {
		uint32_t id;
		int32_t value;
	};
	std::array<Entry, kMaxNumPatchCables> entries{};
	int32_t count = 0;
	// Each entry's polarity in the preset, by index: saved with it, or taken from the first clip bound with the route.
	// Two bits an entry rather than a byte each. Bits from count on are clear.
	std::bitset<kMaxNumPatchCables> polarity_known;
	std::bitset<kMaxNumPatchCables> polarity_value;
	static constexpr int32_t zero = 0;
	void clear() {
		count = 0;
		polarity_known.reset();
		polarity_value.reset();
	}
	[[nodiscard]] std::optional<Polarity> polarityAt(int32_t index) const {
		auto i = static_cast<size_t>(index);
		return polarity_known.test(i) ? std::optional(static_cast<Polarity>(polarity_value.test(i))) : std::nullopt;
	}
	void setPolarityAt(int32_t index, Polarity polarity) {
		auto i = static_cast<size_t>(index);
		polarity_known.set(i);
		// Only bipolar sets the bit: a legacy unipolar route read from an older file is unipolar
		polarity_value.set(i, polarity == Polarity::BIPOLAR);
	}
	// The slot reuseZeroEntry() would hand out, so bindings to it can be detached first.
	[[nodiscard]] const int32_t* zeroEntry() const {
		for (const auto& entry : std::span(entries).first(count)) {
			if (entry.value == 0) {
				return &entry.value;
			}
		}
		return nullptr;
	}
	int32_t* reuseZeroEntry(uint32_t id) {
		for (int32_t i = 0; i < count; ++i) {
			auto& entry = entries.at(i);
			if (entry.value == 0) {
				entry.id = id;
				polarity_known.reset(static_cast<size_t>(i));
				return &entry.value;
			}
		}
		return nullptr;
	}
	[[nodiscard]] std::optional<Polarity> polarity(uint32_t id) const {
		for (int32_t i = 0; i < count; ++i) {
			if (entries.at(i).id == id) {
				return polarityAt(i);
			}
		}
		return std::nullopt;
	}
	// Notes the route's polarity, if it has an entry. Unless replace, one known already is kept.
	void notePolarity(uint32_t id, Polarity polarity, bool replace) {
		for (int32_t i = 0; i < count; ++i) {
			if (entries.at(i).id == id && (replace || !polarity_known.test(static_cast<size_t>(i)))) {
				setPolarityAt(i, polarity);
			}
		}
	}
	// Gives the route's entry, if it has one, this polarity, or none known, as undo restores it.
	void restorePolarity(uint32_t id, std::optional<Polarity> polarity) {
		for (int32_t i = 0; i < count; ++i) {
			if (entries.at(i).id != id) {
				continue;
			}
			if (polarity.has_value()) {
				setPolarityAt(i, *polarity);
			}
			else {
				polarity_known.reset(static_cast<size_t>(i));
			}
		}
	}
	[[nodiscard]] const int32_t* find(uint32_t id) const {
		for (int32_t i = 0; i < count; ++i) {
			if (entries[i].id == id) {
				return &entries[i].value;
			}
		}
		return &zero;
	}
};

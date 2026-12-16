#pragma once

/// @file
/// @brief A write of an instrument slot: the slot lives in its owner's record (a synth track's output or a sound kit
///        row's drum), so writing it is a write of that record, through the record's one write path.

#include "project/instrument_slot.h"
#include "project/record_store.h"

#include <optional>
#include <utility>
#include <variant>

namespace deluge::project {

struct DocOutput;
struct DocDrum;

/// @brief The slot of one owner record, to write, while the owner's record write lasts. The slot is the record's
/// member: a reference taken through it is good until the write ends.
class SlotWriter {
public:
	SlotWriter(RecordWriter<DocOutput> writer, std::optional<InstrumentSlot>& slot) noexcept
	    : writer_{std::in_place_index<0>, std::move(writer)}, slot_{&slot} {}
	SlotWriter(RecordWriter<DocDrum> writer, std::optional<InstrumentSlot>& slot) noexcept
	    : writer_{std::in_place_index<1>, std::move(writer)}, slot_{&slot} {}
	SlotWriter(SlotWriter&&) noexcept = default;
	SlotWriter(const SlotWriter&) = delete;
	SlotWriter& operator=(const SlotWriter&) = delete;
	SlotWriter& operator=(SlotWriter&&) = delete;
	~SlotWriter() = default;

	/// @return The owner's slot, made or emptied through it.
	[[nodiscard]] std::optional<InstrumentSlot>& slot() const { return *slot_; }

private:
	std::variant<RecordWriter<DocOutput>, RecordWriter<DocDrum>> writer_;
	std::optional<InstrumentSlot>* slot_;
};

} // namespace deluge::project

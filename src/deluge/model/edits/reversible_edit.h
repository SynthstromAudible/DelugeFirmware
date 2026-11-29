#pragma once

#include "memory/heaps.h"
#include "model/edits/edit.h"
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <new>
#include <optional>
#include <utility>

class Action;

namespace deluge::edits {

class ReversibleEdit;

/// @brief Frees an inverse made by make_inverse(): destroys it and returns its SDRAM, like every undo record.
struct InverseDelete {
	/// @param edit The inverse to free; may be null.
	void operator()(ReversibleEdit* edit) const noexcept;
};

/// @brief An owning pointer to the Edit that undoes another. Empty when there was no room to make it.
using Inverse = std::unique_ptr<ReversibleEdit, InverseDelete>;

/// @brief What makes successive edits fold into one undo step, the step keeping the oldest state.
enum class MergeKey : uint8_t {
	SWING, ///< The swing amount: a knob turned on and on is one step.
};

/// @brief An Edit that applies and returns its own inverse, as model data.
///
/// The inverse is itself a ReversibleEdit, so undo applies it and keeps the inverse that apply returns, and redo is
/// the same walk the other way. It reads and writes through edits::Context only, never a ModelStack.
class ReversibleEdit {
public:
	ReversibleEdit() = default;
	ReversibleEdit(const ReversibleEdit&) = delete;
	ReversibleEdit& operator=(const ReversibleEdit&) = delete;
	virtual ~ReversibleEdit() = default;

	/// @brief Performs the mutation.
	/// @param ctx The song and project model to mutate.
	/// @return The Edit that undoes this one, made from the state it replaced (empty when there was no room to make
	///         it: the mutation is done, and there is no undo for it); or the error, with nothing changed.
	[[nodiscard]] virtual std::expected<Inverse, Error> apply(Context& ctx) = 0;

	/// @return The bytes this Edit holds, itself included, for the undo budget.
	[[nodiscard]] virtual std::size_t memory_bytes() const noexcept = 0;

	/// @return The key shared by edits that merge into one undo step, or nullopt for an edit that never merges.
	[[nodiscard]] virtual std::optional<MergeKey> merge_key() const noexcept { return std::nullopt; }
};

/// @brief Makes an inverse in SDRAM.
/// @return The inverse, or an empty Inverse when there is no room.
template <std::derived_from<ReversibleEdit> T, class... Args>
[[nodiscard]] Inverse make_inverse(Args&&... args) {
	static_assert(alignof(T) <= 16, "alloc_sdram aligns to 16");
	void* memory = deluge::memory::alloc_sdram(sizeof(T));
	if (memory == nullptr) {
		return Inverse{};
	}
	return Inverse{new (memory) T(std::forward<Args>(args)...)};
}

/// @brief The dispatch point for a ReversibleEdit: applies it and records its inverse in an undo step.
///
/// The edit runs in the same frame as the legacy apply(): inside a LaneOperation, after commitRecording. When
/// @p step already holds an inverse with the edit's merge key, the new inverse is dropped, so the step keeps the
/// oldest state and undo returns to it. An inverse that cannot be recorded (none was made, or there is no room for
/// its record) wipes the undo history, @p step with it: a step missing a record would undo into a state that never
/// existed.
/// @param ctx  The song and project model to mutate.
/// @param edit The Edit to apply.
/// @param step The open undo step to record into, or null when none is open (the edit is then not undoable).
/// @return The edit's error, with nothing changed; or Error::NONE.
[[nodiscard]] Error apply(Context& ctx, ReversibleEdit& edit, Action* step);

} // namespace deluge::edits

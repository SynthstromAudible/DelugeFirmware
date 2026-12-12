#pragma once
/// @file
/// @brief The tempo encoder's quantize and humanize over held auditions, or every row of the clip: its running amount
///        and whether it runs, from the turn that starts it to the release that ends it.
///
/// The gesture draws nothing: each scene that runs it raises its popup from what a turn returns.

#include "project/clip_address.h"
#include "project/note_address.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_edits.h"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace deluge::ui::scenes::services {

/// @brief The quantize amount's reach, in tenths either way: 10 is onto the grid, -10 fully humanized.
inline constexpr int8_t kQuantizePrecision = 10;

/// @brief The tempo encoder's quantize gesture.
class QuantizeGesture {
public:
	/// @brief What a turn of a running gesture did.
	struct Turn {
		int8_t amount = 0;                         ///< the running amount after the turn, in tenths
		std::vector<project::NoteRowAddress> rows; ///< the rows whose notes the turn changed
	};

	/// @brief Whether a gesture runs: started and not yet released.
	[[nodiscard]] bool running() const { return running_; }
	/// @brief The running amount, in tenths: negative humanizes.
	[[nodiscard]] int8_t amount() const { return amount_; }

	/// @brief The gesture started by a turn over held auditions, at no amount: the starting turn moves nothing.
	void start();
	/// @brief A turn of the running gesture: the amount moved by @p offset, held to the reach either way, and the notes
	///        quantized to it.
	/// @param rows         The held auditions' rows; none quantizes every row of the clip.
	/// @param square_ticks One pad column's width at the scene's zoom: the grid.
	/// @return What the turn did; none when the amount was already at its limit that way, which changes nothing.
	std::optional<Turn> turn(int8_t offset, project::ClipAddress clip,
	                         std::optional<std::span<const project::NoteRowAddress>> rows, uint32_t square_ticks,
	                         bind::ClipEdits& edits);
	/// @brief An audition let go while the gesture runs: the host ends it once no audition is held.
	/// @param auditions_left Whether an audition is still held after this release; the gesture runs on while one is.
	void release(project::ClipAddress clip, bool auditions_left, bind::ClipCommands& commands);
	/// @brief The gesture forgotten, as a scene leaving drops its holds.
	void reset();

private:
	int8_t amount_ = 0;
	bool running_ = false;
};

} // namespace deluge::ui::scenes::services

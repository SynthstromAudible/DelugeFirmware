#pragma once

/// @file
/// @brief What the watched sound's engine draws: the scenes name a sound and ask for its overview or what a turned
/// param shows; the host asks that engine's own drawing library and answers in plain numbers.

#include "plugin/types/engine_drawing.h"
#include "project/param_address.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief Which drawing an engine shows (the engine's library names it).
using plugin::DrawingKind;

/// @brief What a scene asks to draw: the overview, or what param @ref param_id (in the engine's own numbering: a
/// classic sound's local param, a float row's param) shows while it is turned.
struct DrawingRequest {
	bool turned = false;   ///< A turned param, not the overview.
	uint32_t param_id = 0; ///< The turned param, when @ref turned.
	bool operator==(const DrawingRequest&) const = default;
};

/// @brief One drawing's data, in plain numbers; which fields mean what follows @ref kind (the wiring maps it onto
/// the views' structs, src/ui/views/oled/engines.cppm).
struct EngineDrawing {
	DrawingKind kind = DrawingKind::None; ///< What to draw; None draws nothing.
	std::array<float, 128> a{};           ///< The solid cycle (cycles: about ±1), or a string's displacement.
	std::array<float, 128> b{};           ///< The dotted cycle.
	std::array<float, 768> frames{};      ///< A table's frames, 128 points each, back to front.
	uint8_t frame_count = 0;              ///< How many of @ref frames are filled.
	std::array<float, 36> grid{};         ///< WFM's from→to depths (6·from + to); DX7's links as from, to pairs.
	std::array<float, 16> marks{};        ///< Op levels 0 to 1, or sample play positions 0 to 1 (NaN: none).
	float x = 0;                          ///< A position (a table's, a pickup's) or a turned value.
	float y = 0;                          ///< A second value: the decay's −60 dB point, 0 to 1 across.
	float z = 0;                          ///< A third: DX7's feedback op (−1 none), a link count.
	uint8_t carriers = 0;                 ///< Bit k: op k + 1 is a carrier.
};

/// @brief Whether the watched sound plays, and a count that moves each time its record does.
struct EngineLive {
	bool sounding = false; ///< Its newest voice sounds.
	uint32_t sequence = 0; ///< Moves on each record: a scene repaints when it moves.
	bool operator==(const EngineLive&) const = default;
};

/// @brief The watched sound's engine view, answered by the host.
class EngineViewPort {
public:
	virtual ~EngineViewPort() = default;
	/// @brief Watch @p sound's layer @p layer (a float sound's; 0 otherwise) from the next render block.
	virtual void watch(project::OwnerId sound, uint8_t layer) = 0;
	/// @brief Watch nothing: drawings answer None.
	virtual void unwatch() = 0;
	/// @brief Whether the watched sound sounds, and its record's count.
	[[nodiscard]] virtual EngineLive live() const = 0;
	/// @brief Fills @p out with what @p r draws for the watched sound: from its newest voice while it sounds, from its
	/// knobs when not; None when nothing is watched, the sound is gone, or its engine has no such drawing.
	virtual void draw(DrawingRequest r, EngineDrawing& out) = 0;
};

} // namespace deluge::ui::scenes::bind

#pragma once
/// @file
/// @brief The keyboard's sidebar: the two columns beside the main pads, each showing one of the eight column
///        functions (legacy's `ColumnControlsKeyboard`).
///
/// A layout with columns hands the sidebar the held pads after its own, and offers it the encoders first: a vertical
/// turn goes to a held column pad, a horizontal turn with a column's top pad held changes that column's function.

#include "music/scales.h"
#include "project/keyboard_state.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/keyboard_columns.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/session_macros.h"
#include "ui/scenes/keyboard/columns/columns.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::scenes::keyboard {

/// @brief What the sidebar acts on: bound by the scene before each call.
struct SidebarBinding {
	project::KeyboardState* state = nullptr;
	Layout* layout = nullptr;
	std::span<PressedPad> pressed; ///< the scene's held pads, so a column switch can kill its key
	bind::KeyboardColumns* port = nullptr;
	bind::ClipEdits* edits = nullptr;
	bind::SessionMacros* macros = nullptr;
	services::GlobalControls* global = nullptr;
	bind::KeyboardSettings settings;
	std::optional<music::ScaleChoice> scale;
	bool shift = false;
	bool affect_entire = false;
	uint32_t now_ms = 0;
};

class Sidebar final : public ColumnHooks {
public:
	void bind(const SidebarBinding& binding) { b_ = binding; }

	void evaluate(std::span<const PressedPad> presses, Layout& layout) override;
	bool vertical(int32_t offset) override;
	bool horizontal(int32_t offset, bool shift) override;
	void render(PadImage& image, Layout& layout) override;

	/// @brief The clip's instrument changed: a DX7 synth gets the DX column on the right unless the user chose that
	///        column; any other instrument loses the DX column (legacy's `checkNewInstrument`).
	/// @param synth The instrument is a synth. @param dx It is a DX7 synth.
	void instrument_changed(bool synth, bool dx);

private:
	static constexpr int32_t kLeft = kWidth;
	static constexpr int32_t kRight = kWidth + 1;
	static constexpr int32_t kSwitchRow = kHeight - 1; ///< the top pad: held, a horizontal turn changes the function

	[[nodiscard]] ColumnContext column_context(Layout& layout, std::span<const PressedPad> presses) const;
	[[nodiscard]] Column& column(project::KeyboardColumn function);
	/// @brief The function after (offset > 0) or before @p from that the layout allows, skipping @p skip and, without a
	///        DX7 synth, the DX column.
	[[nodiscard]] project::KeyboardColumn step(project::KeyboardColumn from, project::KeyboardColumn skip,
	                                           int32_t offset) const;
	/// @brief Mark the held switch pad of column @p x dead, so its release does nothing.
	void kill_switch_key(int32_t x);

	SidebarBinding b_{};
	int8_t left_held_ = -1;
	int8_t right_held_ = -1;

	VelocityColumn velocity_;
	ModColumn mod_;
	ChordColumn chord_;
	SongChordMemColumn song_chord_mem_;
	ChordMemColumn chord_mem_;
	ScaleModeColumn scale_mode_;
	DxColumn dx_;
	SessionColumn session_;
};

} // namespace deluge::ui::scenes::keyboard

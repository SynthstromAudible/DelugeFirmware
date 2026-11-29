#pragma once
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/frame.h"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

/// @file
/// @brief The menu's DX7 parameter page: one param of the DX7 patch and its neighbours, in one of legacy's layouts.
///
/// The page's present member (`nodes/dx.h`'s `DxParamItem::present`) picks the layout, copies the patch's bytes the
/// layout shows and looks up the table words; the view draws them where `DxParam::renderOLED`
/// (`origin/main:src/deluge/gui/menu_item/dx/param.cpp`) does, its fixed labels included, and reads no turn.

namespace deluge::ui::views::oled {

/// @brief A bitmap the page draws as it is: the algorithm's diagram.
struct MenuDxGraphic {
	std::span<const uint8_t> data; ///< `width * num_bytes_tall` bytes
	uint8_t x = 0;                 ///< left edge, in OLED pixels
	uint8_t y = 0;                 ///< top edge, in OLED pixels
	uint8_t width = 0;
	uint8_t height = 0;
	uint8_t num_bytes_tall = 0;
};

/// @brief What the DX7 parameter page shows.
struct MenuDxParam {
	/// The page's layouts: `DxParam::renderOLED`'s arms.
	enum class Layout : uint8_t {
		None,        ///< no patch: the title alone
		Number,      ///< the random detune, the feedback or the oscillator sync: one huge number
		Envelope,    ///< an operator's (or the pitch envelope's) four rates over four levels
		Scaling,     ///< the keyboard scaling: two depths over two curves, the breakpoint between
		Sensitivity, ///< rate scaling, amplitude modulation and velocity sensitivity
		Tuning,      ///< the oscillator mode, coarse, fine and detune, then the output level
		Lfo,         ///< the LFO's speed, delay, sync, waveform and the two depths and pitch sensitivity
		Algorithm,   ///< the "#NN" badge at the title's right, and the diagram
	};
	std::string_view title;
	Layout layout = Layout::None;
	/// `Number`: the value and its least digit count (2 for the random detune, 1 otherwise).
	int32_t number = 0;
	int8_t number_digits = 2;
	/// `Envelope` to `Tuning`: the operator's 21 patch bytes (the pitch envelope's 8, the rest zero), and which of them
	/// is the param shown, drawn inverted.
	std::array<uint8_t, 21> op{};
	/// `Lfo`: the patch's bytes 137 to 143, and which of them is the param shown.
	std::array<uint8_t, 7> lfo{};
	int8_t selected = -1;
	/// `Scaling`: the two curves' names; `Lfo`: the waveform's name.
	std::array<std::string_view, 2> curves{};
	std::string_view lfo_shape;
	/// `Algorithm`: the algorithm, from 0, and its diagram.
	int32_t algorithm = 0;
	MenuDxGraphic diagram{};
};

/// @brief `DxParam::renderOLED`: the title, then the layout, in the canvas's own coordinates (the rows above the
///        48-row panel's visible top included, as legacy draws).
/// @return `entered` on a select press, which the scene reads as going up (`selectButtonPress` answers nothing).
widgets::core::Response menu_dx_param(widgets::oled::OledFrame& f, const MenuDxParam& m);

} // namespace deluge::ui::views::oled

/// @file
/// @brief The DX7 menu pages' members and chain hooks. See `nodes/dx.h`.

#include "ui/scenes/menu/nodes/dx.h"

#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/sound_facts.h"
#include "ui/scenes/browser/browser_scene.h" // DxBrowseItem::on_focus opens this
#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/menu/action.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/nodes/dx_algorithms.h"
#include "ui/scenes/menu/nodes/dx_tables.h"
#include "ui/scenes/menu/nodes/sound_osc.h" // modulator0_volume and osc0_type, the shortcuts with a DX7 fallback
#include "ui/scenes/menu/relevance.h"
#include "ui/scenes/profile.h"

#include "ui/gfx/oled/font.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/text.h"

#include "base/string_format.h"
#include "instruments/classic/state_access.h"
#include "project/device_settings.h"
#include "project/features.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace deluge::ui::scenes::menu::nodes {

namespace {

using deluge::l10n::String;
using deluge::ui::gfx::oled::kTextHugeSizeY;
using deluge::ui::gfx::oled::kTextHugeSpacingX;
using deluge::ui::gfx::oled::kTextSizeYUpdated;
using deluge::ui::gfx::oled::kTextSpacingX;
using deluge::ui::gfx::oled::kTextTitleSizeY;
using deluge::ui::gfx::oled::kTextTitleSpacingX;

size_t depth_of(const MenuState& state) {
	return state.depth < kMenuDepth ? state.depth : 0;
}

const Node* focused_of(const MenuState& state) {
	return state.depth < kMenuDepth ? state.path[state.depth] : nullptr;
}

/// @brief The focused node's title, its digits (if any) in @p scratch.
std::string_view title_of(const MenuState& state, deluge::ui::shell::TextScratch& scratch) {
	const Node* node = focused_of(state);
	return node != nullptr ? deluge_profile().text_or_digits(node->title, scratch) : std::string_view{};
}

/// @brief A DX7 list as `MenuItem::drawItemsForOled` (`origin/main:src/deluge/gui/menu_item/menu_item.cpp`) draws it:
///        @p names (at most 32) as rows in @p text, under @p title, SHIFT moving five rows a detent.
deluge::ui::views::oled::MenuList list_of(std::string_view title, std::span<const std::string_view> names,
                                          DxListRows& text) {
	const size_t n = std::min(names.size(), text.rows.size());
	for (size_t i = 0; i < n; i++) {
		text.rows[i] = deluge::ui::widgets::oled::ListRow{.label = names[i]};
	}
	return deluge::ui::views::oled::MenuList{
	    .title = title,
	    .rows = std::span<const deluge::ui::widgets::oled::ListRow>{text.rows.data(), n},
	    .accelerate = true,
	    .empty_press_enters = false,
	};
}

/// @brief Draw @p m on the focused level's list.
deluge::ui::widgets::core::Response draw_menu_list(deluge::ui::widgets::oled::OledFrame& f, MenuState& state,
                                                   const deluge::ui::views::oled::MenuList& m) {
	const size_t d = depth_of(state);
	return deluge::ui::views::oled::menu_list(f, m, state.list[d], state.scroll[d]);
}

/// @brief The state of the sound the menu edits, if the facts know it.
const deluge::instruments::classic::SoundState* sound_of(const MenuContext& ctx) {
	return ctx.ports.sound != nullptr && ctx.addresses.slot ? ctx.ports.sound->sound_state(*ctx.addresses.slot)
	                                                        : nullptr;
}

/// @brief The sound's DX7 engine's patch, the one every DX7 page edits; none where the sound holds none.
std::optional<deluge::instruments::classic::DxPatchState> patch_of(const MenuContext& ctx) {
	const deluge::instruments::classic::SoundState* sound = sound_of(ctx);
	const deluge::instruments::classic::DxPatchState* patch =
	    sound != nullptr ? deluge::instruments::classic::dx7_patch(*sound) : nullptr;
	return patch != nullptr ? std::optional{*patch} : std::nullopt;
}

/// @brief The patch the DX7 pages show this tick: the one a turn staged (`MenuWalkState::pending_dx_patch`), until
///        `after_render` writes it, else the sound's.
std::optional<deluge::instruments::classic::DxPatchState> shown_patch(const MenuContext& ctx, const MenuState& state) {
	return state.walk.pending_dx_patch ? state.walk.pending_dx_patch : patch_of(ctx);
}

/// @brief Stage @p patch for `after_render` to write: a render never writes the model.
void stage_patch(MenuState& state, const deluge::instruments::classic::DxPatchState& patch) {
	state.walk.pending_dx_patch = patch;
}

/// @brief Write the patch a turn staged, if any, and clear it (`CustomItem::commit_pending`).
/// @return Whether a write request was issued.
bool commit_staged_patch(const MenuContext& ctx, MenuState& state) {
	const std::optional<deluge::instruments::classic::DxPatchState> patch =
	    std::exchange(state.walk.pending_dx_patch, std::nullopt);
	if (!patch || ctx.ports.sound_writes == nullptr || !ctx.addresses.slot) {
		return false;
	}
	(void)ctx.ports.sound_writes->write_dx_patch(*ctx.addresses.slot, *patch);
	return true;
}

/// @brief The focused level's list, put on @p cursor.
void focus_list(MenuState& state, int16_t cursor) {
	const size_t d = depth_of(state);
	state.list[d] = deluge::ui::widgets::core::ListState{};
	state.list[d].cursor = cursor;
	state.scroll[d] = deluge::ui::widgets::core::ScrollText{};
}

using PatchBytes = std::array<uint8_t, 156>;

/// @brief `origin/main:src/deluge/gui/menu_item/dx/param.cpp`'s `show`: @p text on one of the page's two rows at a
///        character column, inverted when it is the param shown.
void show(deluge::ui::widgets::oled::OledFrame& p, std::string_view text, int32_t row, int32_t column,
          bool inverted = false) {
	using namespace deluge::ui::gfx::oled;
	const int32_t y = 7 + (2 + row) * (kTextSizeYUpdated + 2);
	const int32_t x = 5 + column * kTextSpacingX;
	p.glyphs(text, x, y, kTextSpacingX, kTextSizeYUpdated);
	if (inverted) {
		p.invert(Rect{x - 1, y - 1, kTextSpacingX * static_cast<int32_t>(text.size()) + 1, kTextSizeYUpdated + 2});
	}
}

/// @brief `show`'s number form: at least two digits.
void show(deluge::ui::widgets::oled::OledFrame& p, int32_t value, int32_t row, int32_t column, bool inverted = false) {
	char digits[12];
	intToString(value, digits, 2);
	show(p, digits, row, column, inverted);
}

/// @brief `origin/main:src/deluge/gui/menu_item/dx/param.cpp`'s `renderEnvelope`: rates over levels; `op` 6 is the
/// pitch envelope.
void draw_envelope(deluge::ui::widgets::oled::OledFrame& p, const PatchBytes& params, int32_t op, int32_t idx) {
	show(p, "rate", 0, 0);
	show(p, "levl", 1, 0);
	for (int32_t i = 0; i < 4; i++) {
		show(p, params[op * 21 + i], 0, 5 + i * 3, i == idx);
		show(p, params[op * 21 + 4 + i], 1, 5 + i * 3, i + 4 == idx);
	}
}

/// @brief `origin/main:src/deluge/gui/menu_item/dx/param.cpp`'s `renderScaling`: the two depths over the two curves,
/// the breakpoint between them.
void draw_scaling(deluge::ui::widgets::oled::OledFrame& p, const PatchBytes& params, int32_t op, int32_t idx) {
	using namespace deluge::ui::gfx::oled;
	for (int32_t i = 0; i < 2; i++) {
		show(p, params[op * 21 + 9 + i], 0, 1 + i * 11, 9 + i == idx);
		show(p, dx::curve_name(params[op * 21 + 11 + i]), 1, 1 + i * 11, 11 + i == idx);
	}
	const int32_t y = 7 + 2 * (kTextSizeYUpdated + 2) + ((kTextSizeYUpdated + 1) >> 1);
	const int32_t x = 14 + 6 * kTextSpacingX;
	char digits[12];
	intToString(params[op * 21 + 8], digits, 2);
	p.glyphs(digits, x, y, kTextSpacingX, kTextSizeYUpdated);
	if (idx == 8) {
		p.invert(Rect{x - 1, y - 1, kTextSpacingX * 2 + 1, kTextSizeYUpdated + 2});
	}
}

/// @brief `origin/main:src/deluge/gui/menu_item/dx/param.cpp`'s `renderSensParams`.
void draw_sensitivity(deluge::ui::widgets::oled::OledFrame& p, const PatchBytes& params, int32_t op, int32_t idx) {
	show(p, "rate scale", 0, 1);
	show(p, params[op * 21 + 13], 0, 12, idx == 13);
	show(p, "ampmod", 1, 0);
	show(p, params[op * 21 + 14], 1, 7, idx == 14);
	show(p, "velo", 1, 11);
	show(p, params[op * 21 + 15], 1, 16, idx == 15);
}

/// @brief `origin/main:src/deluge/gui/menu_item/dx/param.cpp`'s `renderTuning`: the mode, coarse, fine and detune
/// (shown from -7), then the level.
void draw_tuning(deluge::ui::widgets::oled::OledFrame& p, const PatchBytes& params, int32_t op, int32_t idx) {
	show(p, params[op * 21 + 17] != 0 ? "fixed" : "ratio", 0, 1, idx == 17);
	for (int32_t i = 0; i < 3; i++) {
		int32_t value = params[op * 21 + 18 + i];
		if (i + 18 == 20) {
			value -= 7;
		}
		show(p, value, 0, 7 + i * 3, i + 18 == idx);
	}
	show(p, "level", 1, 1);
	show(p, params[op * 21 + 16], 1, 7, idx == 16);
}

/// @brief `origin/main:src/deluge/gui/menu_item/dx/param.cpp`'s `renderLFO`.
void draw_lfo(deluge::ui::widgets::oled::OledFrame& p, const PatchBytes& params, int32_t param) {
	for (int32_t i = 0; i < 2; i++) {
		show(p, params[137 + i], 0, 1 + i * 3, 137 + i == param);
	}
	for (int32_t i = 0; i < 2; i++) {
		show(p, i == 0 ? "pitch" : "  amp", 1, 1 + i * 9);
		show(p, params[139 + i], 1, 1 + i * 9 + 6, i + 139 == param);
	}
	show(p, params[141] != 0 ? "sync" : "    ", 0, 7, param == 141);
	show(p, dx::lfo_shape(params[142]), 0, 12, param == 142);
	char digits[12];
	intToString(params[143], digits, 1);
	show(p, digits, 1, 10, param == 143);
}

/// @brief `origin/main:src/deluge/gui/menu_item/dx/param.cpp`'s `renderAlgorithm`: a "#NN" badge inverted at the
/// title's right, and the diagram.
void draw_algorithm(deluge::ui::widgets::oled::OledFrame& p, int32_t top, const PatchBytes& params) {
	using namespace deluge::ui::gfx::oled;
	const int32_t algorithm = std::min<int32_t>(params[134], static_cast<int32_t>(kDxAlgorithms) - 1);
	char badge[12] = "#";
	intToString(algorithm + 1, badge + 1, 2);
	constexpr int32_t kBadgePadding = 2;
	const int32_t width = p.canvas.get_string_width_in_pixels(badge, kTextTitleSizeY);
	const int32_t panel_width = p.bounds().w;
	const int32_t separator_y = 12 + top; // `kScreenTitleSeparatorY`
	const int32_t x = panel_width - width - 2 * kBadgePadding;
	p.glyphs(badge, x + kBadgePadding, top + 1, kTextTitleSpacingX, kTextTitleSizeY);
	p.invert(Rect{x, top, panel_width - x, separator_y - 2 - top + 1});
	const DxAlgorithmDiagram& d = dx_algorithm_diagram(static_cast<size_t>(algorithm));
	p.graphic(d.data.data(), d.x, d.y, d.width, d.height, d.num_bytes_tall);
}

/// @brief `DxParam::drawPixelsForOled` for @p param of @p patch, on the panel frame @p p.
/// @param top The panel's first visible row, `OLED_MAIN_TOPMOST_PIXEL` on the 48-row panel.
void draw_param(deluge::ui::widgets::oled::OledFrame& p, int32_t top,
                const deluge::instruments::classic::DxPatchState& patch, int16_t param) {
	using namespace deluge::ui::gfx::oled;
	const PatchBytes& params = patch.params;
	if (param < 0 || param == 135 || param == 136) {
		// The random detune, the feedback and the sync: one huge number.
		char digits[12];
		intToString(param < 0 ? patch.random_detune : params[param], digits, param < 0 ? 2 : 1);
		p.glyphs(digits, 50, 20, kTextHugeSpacingX, kTextHugeSizeY);
		return;
	}
	const int32_t op = param / dx::kOperatorParams;
	const int32_t idx = param % dx::kOperatorParams;
	if (param < dx::kFirstGlobal + 8 && idx < 8) {
		draw_envelope(p, params, op, idx); // `op` 6 is the pitch envelope
	}
	else if (param < dx::kFirstGlobal && idx < 13) {
		draw_scaling(p, params, op, idx);
	}
	else if (param < dx::kFirstGlobal && idx < 16) {
		draw_sensitivity(p, params, op, idx);
	}
	else if (param < dx::kFirstGlobal) {
		draw_tuning(p, params, op, idx);
	}
	else if (param == 134) {
		draw_algorithm(p, top, params);
	}
	else if (param >= 137 && param <= dx::kLastParam) {
		draw_lfo(p, params, param);
	}
}

} // namespace

bool sound_is_dx7(const MenuContext& ctx) {
	return relevance::is_dx7(ctx);
}

// ---------------------------------------------------------------------------------------------
// `DxBrowseMenu` (`origin/main:src/deluge/gui/menu_item/dx/browse.cpp`)

void DxBrowseItem::on_focus(const MenuContext& ctx, MenuState& state) const {
	// `beginSession` (`origin/main:src/deluge/gui/menu_item/dx/browse.cpp`): `shouldGoUpOneLevelOnBegin`, then
	// `openUI(&dxBrowser)`. The menu sets the go-up when it pushes the browser.
	browser::browser_scene().open(ctx);
	state.walk.pending_scene =
	    deluge::ui::shell::SceneId{browser::kBrowserSceneKind, static_cast<uint16_t>(browser::BrowserId::DxSyx)};
}

std::string_view DxBrowseItem::present(const MenuState& state, DxListRows& text) const {
	return title_of(state, text.scratch);
}

deluge::ui::widgets::core::Response DxBrowseItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                       const MenuContext& /*ctx*/, MenuState& state) const {
	DxListRows text;
	deluge::ui::views::oled::menu_title(f, present(state, text)); // never on screen: left the tick it is entered
	return {};
}

deluge::ui::shell::Result DxBrowseItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                               const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                               const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {};
}

// ---------------------------------------------------------------------------------------------
// `DxCartridge` (`origin/main:src/deluge/gui/menu_item/dx/cartridge.cpp`)

namespace {

/// @brief Load program @p program of the bank the last read loaded into the sound's DX7.
/// @return Whether a load request was issued.
bool load_program(const MenuContext& ctx, int32_t program) {
	if (ctx.ports.sound_writes == nullptr || !ctx.addresses.slot) {
		return false;
	}
	(void)ctx.ports.sound_writes->load_dx_program(*ctx.addresses.slot, program);
	return true;
}

} // namespace

void DxCartridgeItem::on_focus(const MenuContext& ctx, MenuState& state) const {
	// `beginSession`'s `loadPatch()` on the first program: the read put `currentValue` there.
	focus_list(state, 0);
	load_program(ctx, 0);
}

deluge::ui::views::oled::MenuList DxCartridgeItem::present(const MenuContext& ctx, const MenuState& state,
                                                           DxListRows& text) const {
	const std::string_view title = title_of(state, text.scratch);
	if (const std::optional<bind::DxCartridgeNames> bank =
	        ctx.ports.sound != nullptr ? ctx.ports.sound->dx_cartridge() : std::optional<bind::DxCartridgeNames>{}) {
		text.bank = *bank;
	}
	const size_t count = static_cast<size_t>(std::clamp<int32_t>(text.bank.count, 0, 32));
	std::array<std::string_view, 32> names{};
	for (size_t i = 0; i < count; i++) {
		names[i] = std::string_view{text.bank.names[i].data()};
	}
	return list_of(title, std::span<const std::string_view>{names.data(), count}, text);
}

deluge::ui::widgets::core::Response DxCartridgeItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                          const MenuContext& ctx, MenuState& state) const {
	DxListRows text;
	const deluge::ui::views::oled::MenuList m = present(ctx, state, text);
	if (m.rows.empty()) {
		deluge::ui::views::oled::menu_title(f, m.title); // `drawPixelsForOled` draws nothing with no bank
		return {};
	}
	deluge::ui::widgets::core::ListState& list = state.list[depth_of(state)];
	// `selectEncoderAction`: the cursor clamps to the bank, and only a move loads the program.
	list.freeze_cursor = true;
	if (const auto t = static_cast<int32_t>(deluge::ui::widgets::oled::select_delta(f)); t != 0) {
		const int32_t next = std::clamp<int32_t>(list.cursor + t, 0, static_cast<int32_t>(m.rows.size()) - 1);
		if (next != list.cursor) {
			list.cursor = static_cast<int16_t>(next);
			state.walk.pending_dx_program = next; // loaded by `commit_pending`, after the render
			f.gate().request_repaint();
		}
	}
	const deluge::ui::widgets::core::Response resp = draw_menu_list(f, state, m);
	if (resp.entered) {
		// `selectButtonPress`: `soundEditor.exitCompletely()`.
		state.walk.exit_completely = true;
	}
	return resp;
}

bool DxCartridgeItem::commit_pending(const MenuContext& ctx, MenuState& state) const {
	const std::optional<int32_t> program = std::exchange(state.walk.pending_dx_program, std::nullopt);
	return program && load_program(ctx, *program);
}

deluge::ui::widgets::core::InputClaims DxCartridgeItem::owned_input(const MenuContext& /*ctx*/,
                                                                    const MenuState& /*state*/) const {
	return kListInput;
}

deluge::ui::shell::Result DxCartridgeItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                                  const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                  const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {};
}

// ---------------------------------------------------------------------------------------------
// `DxEngineSelect` (`origin/main:src/deluge/gui/menu_item/dx/engine_select.cpp`)

namespace {

/// The three engine modes, in the order `DxEngineSelect::drawPixelsForOled` lists them.
constexpr std::array<std::string_view, 3> kEngineModes{"auto", "modern", "vintage"};

} // namespace

size_t dx_engine_names(const MenuContext& /*ctx*/, std::span<std::string_view> out) {
	const size_t count = std::min(kEngineModes.size(), out.size());
	std::copy_n(kEngineModes.begin(), count, out.begin());
	return count;
}

void DxEngineSelectItem::on_focus(const MenuContext& ctx, MenuState& state) const {
	const std::optional<deluge::instruments::classic::DxPatchState> patch = shown_patch(ctx, state);
	focus_list(state, static_cast<int16_t>(patch ? patch->engine_mode : 0));
}

void DxEngineSelectItem::on_reread(const MenuContext& ctx, MenuState& state) const {
	// `DxEngineSelect::readValueAgain`: `currentValue` is the patch's engine mode.
	const std::optional<deluge::instruments::classic::DxPatchState> patch = shown_patch(ctx, state);
	state.list[depth_of(state)].cursor = static_cast<int16_t>(patch ? patch->engine_mode : 0);
}

deluge::ui::views::oled::MenuList DxEngineSelectItem::present(const MenuState& state, DxListRows& text) const {
	return list_of(title_of(state, text.scratch), kEngineModes, text);
}

deluge::ui::widgets::core::Response DxEngineSelectItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                             const MenuContext& ctx, MenuState& state) const {
	deluge::ui::widgets::core::ListState& list = state.list[depth_of(state)];
	// `selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/dx/engine_select.cpp`): a turn that would leave the
	// three modes does nothing at all, rather than stopping at the end.
	list.freeze_cursor = true;
	if (const auto t = static_cast<int32_t>(deluge::ui::widgets::oled::select_delta(f)); t != 0) {
		const int32_t next = list.cursor + t;
		if (next >= 0 && next < std::ssize(kEngineModes)) {
			if (std::optional<deluge::instruments::classic::DxPatchState> patch = shown_patch(ctx, state)) {
				patch->engine_mode = static_cast<uint8_t>(next);
				stage_patch(state, *patch);
			}
			list.cursor = static_cast<int16_t>(next);
			f.gate().request_repaint();
		}
	}
	DxListRows text;
	return draw_menu_list(f, state, present(state, text)); // SELECT ascends: `selectButtonPress` answers nothing
}

bool DxEngineSelectItem::commit_pending(const MenuContext& ctx, MenuState& state) const {
	return commit_staged_patch(ctx, state);
}

deluge::ui::widgets::core::InputClaims DxEngineSelectItem::owned_input(const MenuContext& /*ctx*/,
                                                                       const MenuState& /*state*/) const {
	return kListInput;
}

deluge::ui::shell::Result DxEngineSelectItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                                     const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                     const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {};
}

// ---------------------------------------------------------------------------------------------
// `DxGlobalParams` (`origin/main:src/deluge/gui/menu_item/dx/global_params.cpp`)

void DxGlobalParamsItem::on_focus(const MenuContext& /*ctx*/, MenuState& state) const {
	focus_list(state, state.dx.global_cursor);
}

deluge::ui::views::oled::MenuList DxGlobalParamsItem::present(const MenuState& state, DxListRows& text) const {
	std::array<std::string_view, dx::kGlobalRows> names{};
	for (int32_t row = 0; row < dx::kGlobalRows; row++) {
		names[row] = dx::global_row(row);
	}
	return list_of(title_of(state, text.scratch), names, text);
}

deluge::ui::widgets::core::Response DxGlobalParamsItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                             const MenuContext& /*ctx*/, MenuState& state) const {
	DxListRows text;
	const deluge::ui::widgets::core::Response resp = draw_menu_list(f, state, present(state, text));
	const int16_t cursor = state.list[depth_of(state)].cursor;
	state.dx.global_cursor = cursor;
	if (resp.entered) {
		// `selectButtonPress` (`origin/main:src/deluge/gui/menu_item/dx/global_params.cpp`): the param, or the operator
		// `6 - N` for "operator N".
		if (const int16_t param = dx::global_row_param(cursor); param >= 0) {
			state.dx.param = param;
		}
		else {
			state.dx.op = static_cast<int8_t>(6 + param);
		}
	}
	return resp;
}

deluge::ui::widgets::core::InputClaims DxGlobalParamsItem::owned_input(const MenuContext& /*ctx*/,
                                                                       const MenuState& /*state*/) const {
	return kListInput;
}

deluge::ui::shell::Result DxGlobalParamsItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                                     const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                     const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {};
}

const Node* dx_global_params_chain(const MenuContext& /*ctx*/, const MenuState& state) {
	return dx::global_row_param(state.dx.global_cursor) >= 0 ? &dx_param : &dx_operator_params;
}

// ---------------------------------------------------------------------------------------------
// `DxOperatorParams` (`origin/main:src/deluge/gui/menu_item/dx/operator_params.cpp`)

void DxOperatorParamsItem::on_focus(const MenuContext& /*ctx*/, MenuState& state) const {
	focus_list(state, state.dx.operator_cursor);
}

deluge::ui::views::oled::MenuList DxOperatorParamsItem::present(const MenuState& state, DxListRows& text) const {
	// `FormattedTitle::format(N)`: "DX7 operator *" with its asterisk replaced by the operator's number.
	const std::string_view format = deluge::ui::scenes::text_lookup(sid(String::STRING_FOR_DX_OPERATOR_PARAMS));
	const size_t n = std::min(format.size(), text.title.size());
	std::copy_n(format.begin(), n, text.title.begin());
	if (const size_t star = format.find('*'); star < n) {
		text.title[star] = static_cast<char>('0' + (6 - state.dx.op));
	}
	std::array<std::string_view, dx::kOperatorRows> names{};
	for (int32_t row = 0; row < dx::kOperatorRows; row++) {
		names[row] = dx::operator_row(row);
	}
	return list_of(std::string_view{text.title.data(), n}, names, text);
}

deluge::ui::widgets::core::Response DxOperatorParamsItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                               const MenuContext& /*ctx*/, MenuState& state) const {
	DxListRows text;
	const deluge::ui::widgets::core::Response resp = draw_menu_list(f, state, present(state, text));
	const int16_t cursor = state.list[depth_of(state)].cursor;
	state.dx.operator_cursor = cursor;
	if (resp.entered) {
		// `DxOperatorParams::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/dx/operator_params.cpp`)
		state.dx.param = dx::operator_row_param(state.dx.op, cursor);
	}
	return resp;
}

deluge::ui::widgets::core::InputClaims DxOperatorParamsItem::owned_input(const MenuContext& /*ctx*/,
                                                                         const MenuState& /*state*/) const {
	return kListInput;
}

deluge::ui::shell::Result DxOperatorParamsItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                                       const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                       const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {};
}

const Node* dx_operator_params_chain(const MenuContext& /*ctx*/, const MenuState& /*state*/) {
	return &dx_param;
}

// ---------------------------------------------------------------------------------------------
// `DxParam` (`origin/main:src/deluge/gui/menu_item/dx/param.cpp`)

deluge::ui::widgets::core::Response DxParamItem::draw(deluge::ui::widgets::oled::OledFrame& f, const MenuContext& ctx,
                                                      MenuState& state) const {
	std::optional<deluge::instruments::classic::DxPatchState> patch = shown_patch(ctx, state);
	int16_t& param = state.dx.param;
	f.claim_turn();
	f.claim_horizontal();
	if (const auto t = static_cast<int32_t>(deluge::ui::widgets::oled::select_delta(f)); t != 0 && patch) {
		// `DxParam::selectEncoderAction` and `DxParam::setValue`: oscillator 1's patch, always.
		if (param >= 0 && param <= dx::kLastParam) {
			const int32_t value = patch->params[param] + t;
			patch->params[param] = static_cast<uint8_t>(std::clamp<int32_t>(value, 0, dx::upper_limit(param)));
		}
		else if (param == dx::kRandomDetune) {
			patch->random_detune = std::clamp<int32_t>(patch->random_detune + t, 0, dx::upper_limit(param));
		}
		stage_patch(state, *patch); // written by `commit_pending`, after the render
		f.gate().request_repaint();
	}
	if (const int8_t h = f.horizontal(); h != 0) {
		// `DxParam::horizontalEncoderAction`, each arm ending in `readValueAgain`, which sets the pad's
		// blink up; the Shift arm returns before it outside the operators and the pitch envelope's first rate.
		if (!f.shift()) {
			param = dx::step_param(param, h);
			state.dx.pad_blink = true;
			state.dx.flash_restart = true;
		}
		else if (patch && param >= 0 && param <= dx::kFirstGlobal) {
			// `patch` is legacy's `!patch` test, which never fires: a DX7 source always has a patch, and so do its
			// facts.
			param = dx::step_operator(param, h, patch->params).value_or(param);
			state.dx.pad_blink = true;
			state.dx.flash_restart = true;
		}
		f.gate().request_repaint();
	}

	if (std::exchange(state.dx.flash_restart, false)) {
		state.dx.flash_anchor_ms = f.now_ms();
	}

	std::array<char, 32> title{};
	deluge::ui::widgets::oled::title(f, std::string_view{title.data(), dx::title(state.dx.param, title)});
	state.tick.render_resp = {};
	f.claim_select();
	if (f.select_pressed()) {
		state.tick.render_resp.entered = true; // `selectButtonPress` answers nothing: SELECT goes up
	}
	if (const std::optional<deluge::instruments::classic::DxPatchState> shown = shown_patch(ctx, state)) {
		// Legacy draws in the canvas's own coordinates, the rows above the panel's visible top included.
		deluge::ui::widgets::oled::OledFrame panel = deluge::ui::widgets::oled::panel_frame(f);
		draw_param(panel, f.origin.y, *shown, state.dx.param);
	}
	return state.tick.render_resp;
}

bool DxParamItem::commit_pending(const MenuContext& ctx, MenuState& state) const {
	return commit_staged_patch(ctx, state);
}

deluge::ui::widgets::core::InputClaims DxParamItem::owned_input(const MenuContext& /*ctx*/,
                                                                const MenuState& /*state*/) const {
	return {.turn = true, .horizontal = true, .select = true};
}

void DxParamItem::on_focus(const MenuContext& /*ctx*/, MenuState& state) const {
	state.dx.pad_blink = std::exchange(state.dx.blink_on_focus, false);
	state.dx.flash_restart = true; // `beginSession`'s `readValueAgain`
}

void DxParamItem::on_reread(const MenuContext& /*ctx*/, MenuState& state) const {
	// `DxParam::readValueAgain` sets the param's pad blink up and restarts the side column's flash.
	state.dx.pad_blink = true;
	state.dx.flash_restart = true;
}

std::optional<ItemBlink> DxParamItem::own_blink(const MenuContext& ctx, const MenuState& state) const {
	// `origin/main:src/deluge/gui/menu_item/dx/param.cpp`'s `renderScaling` sets the breakpoint note's pad blinking on
	// every draw of a keyboard scaling param over the isomorphic keyboard, after `readValueAgain` and `beginScreen`
	// have unset it.
	const int16_t param = state.dx.param;
	if (param >= 0 && param < dx::kFirstGlobal && param % dx::kOperatorParams >= 8 && param % dx::kOperatorParams <= 12
	    && ctx.ports.clips != nullptr) {
		if (const std::optional<bind::IsomorphicKeyboard> keyboard = ctx.ports.clips->isomorphic_keyboard()) {
			// The staged patch: the grid draws after the OLED and before `after_render`, so a breakpoint turn moves the
			// blink on its own tick.
			const std::optional<deluge::instruments::classic::DxPatchState> patch = shown_patch(ctx, state);
			const int32_t breakpoint = param - param % dx::kOperatorParams + 8;
			const std::optional<dx::Pad> pad =
			    patch ? dx::breakpoint_pad(patch->params[breakpoint], keyboard->scroll_offset, keyboard->row_interval)
			          : std::nullopt;
			// `setupShortcutBlink(x, y, 2)`, or the unset for a note off the grid.
			return pad ? ItemBlink{.x = pad->x, .y = pad->y, .valid = true, .freq_mask = 2} : ItemBlink{};
		}
	}
	const std::optional<dx::Pad> pad = state.dx.pad_blink ? dx::param_pad(state.dx.param) : std::nullopt;
	return pad ? ItemBlink{.x = pad->x, .y = pad->y, .valid = true} : ItemBlink{};
}

bool DxParamItem::shortcut_pad(const MenuContext& /*ctx*/, MenuState& state, uint8_t x, uint8_t y) const {
	if (const std::optional<int16_t> param = dx::pad_param(x, y)) {
		state.dx.param = *param;
		state.dx.pad_blink = true; // `readValueAgain` sets the new param's blink up
		state.dx.flash_restart = true;
	}
	// "even if we didn't find param, we want to return true so that we ignore other non-dx shortcut presses".
	return true;
}

bool dx_pad_layout(const MenuContext& /*ctx*/, const MenuState& state) {
	return focused_of(state) == &dx_param;
}

deluge::ui::shell::Result DxParamItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                              const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                              const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {};
}

// ---------------------------------------------------------------------------------------------
// `osc::Type::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/osc/type.h`), on the synth mode

const Node* mode_chain(const MenuContext& ctx, const MenuState& /*state*/) {
	return sound_is_dx7(ctx) ? &dx_menu : nullptr;
}

const Node* dx_shortcut_fallback(const Node& refused, const MenuContext& ctx, uint8_t x) {
	// Legacy tests `soundEditor.currentSource`, which the refused `setup()` has not yet set, so it is the source the
	// previous menu left; this tests the pad's own source, oscillator 1's being the DX7's (DIFFERENCES D90).
	if ((x & 1) != 0 || !sound_is_dx7(ctx)) {
		return nullptr;
	}
	if (&refused == &modulator0_volume) {
		return &dx_param;
	}
	// Oscillator 1's type on main showed the DX7 there, its SELECT entering "DX7 source": the DX7's column does.
	return &refused == &osc0_type ? &dx7_engine : nullptr;
}

} // namespace deluge::ui::scenes::menu::nodes

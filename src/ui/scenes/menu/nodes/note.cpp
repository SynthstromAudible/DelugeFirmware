#include "ui/scenes/menu/nodes/note.h"

#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/services/note_edit_session.h"

#include "base/notify/notice_queue.h"
#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

using deluge::project::Iterance;

namespace deluge::ui::scenes::menu::nodes {

namespace {

/// Copies as much of @p text as fits in @p out and returns how much that was -- the shared tail of
/// every `ValueTextFn` body below.
size_t write_text(std::string_view text, std::span<char> out) {
	size_t n = std::min(text.size(), out.size());
	if (n > 0) {
		std::memcpy(out.data(), text.data(), n);
	}
	return n;
}

/// `InstrumentClipView::getFillString` (`origin/main:src/deluge/gui/views/instrument_clip_view.cpp`): each
/// `deluge::project::FillMode`'s word, by value.
constexpr std::array<std::string_view, 3> kFillWords{"OFF", "NOT FILL", "FILL"};
static_assert(std::to_underlying(deluge::project::FillMode::OFF) == 0
                  && std::to_underlying(deluge::project::FillMode::NOT_FILL) == 1
                  && std::to_underlying(deluge::project::FillMode::FILL) == 2,
              "kFillWords is indexed by deluge::project::FillMode");

/// @brief `IteranceDivisor::readCurrentValue`/`writeCurrentValue`'s "OFF becomes 1of1" conversion
///        (`origin/main:src/deluge/gui/menu_item/note/iterance_divisor.h`,
///        `origin/main:src/deluge/gui/menu_item/note_row/iterance_divisor.h`), shared by both families' divisor and
///        step hooks -- the note version and the row version read the conversion the same way once each has its own raw
///        `Iterance`.
Iterance resolved_iterance(Iterance iterance) {
	if (iterance == deluge::project::kIteranceOff) {
		iterance = deluge::project::kIteranceCustom;
	}
	return iterance;
}

// -------------------------------------------------------------------------------------------
// What the leaves edit: the session's targets, through the note-edit port. With no port or no session (a harness that
// installs neither, a whole-tree sweep) every read answers as if nothing were selected and no write happens.
// -------------------------------------------------------------------------------------------

/// @brief What a row made by its first write starts with (`NoteRow`'s own defaults): what the row editor shows for a
///        melodic pitch that has no row yet.
/// @{
constexpr int32_t kNewRowProbability = deluge::project::kProbabilityValueCount;
constexpr Iterance kNewRowIterance = deluge::project::kIteranceOff;
constexpr int32_t kNewRowFill = std::to_underlying(deluge::project::FillMode::OFF);
/// @}

/// @brief The leftmost note target, which a read shows.
std::optional<project::NoteSpan> note_target(const MenuContext& ctx) {
	if (ctx.ports.note_session == nullptr) {
		return std::nullopt;
	}
	return ctx.ports.note_session->leftmost_target();
}

/// @brief The selected row, which the row editor reads and writes.
std::optional<project::RowAddress> row_address(const MenuContext& ctx) {
	if (ctx.ports.note_session == nullptr) {
		return std::nullopt;
	}
	const std::optional<services::SelectedRow> selected = ctx.ports.note_session->selected_row();
	return selected.has_value() ? std::optional{selected->row} : std::nullopt;
}

/// @brief A note read of the leftmost target through @p read; 0 with nothing to read.
// TODO(c++26): take std::function_ref<…> once the device's libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1 does
// not).
template <typename Read>
int32_t note_read(const MenuContext& ctx, Read read) {
	const std::optional<project::NoteSpan> target = note_target(ctx);
	if (!target.has_value() || ctx.ports.note_edits == nullptr) {
		return 0;
	}
	return read(*ctx.ports.note_edits, *target).value_or(0);
}

/// @brief A row read of the selected row through @p read: @p new_row for a pitch with no row yet, 0 with nothing to
///        read.
// TODO(c++26): take std::function_ref<…> once the device's libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1 does
// not).
template <typename Read>
int32_t row_read(const MenuContext& ctx, Read read, int32_t new_row) {
	const std::optional<project::RowAddress> target = row_address(ctx);
	if (!target.has_value() || ctx.ports.note_edits == nullptr) {
		return 0;
	}
	if (std::holds_alternative<project::PitchRow>(*target)) {
		return new_row;
	}
	return read(*ctx.ports.note_edits, *target).value_or(0);
}

/// @brief Change every note target as @p change says. The held notes are turned, so none deletes on its release.
void change_notes(const MenuContext& ctx, project::NoteParamChange change) {
	if (ctx.ports.note_session == nullptr || ctx.ports.note_edits == nullptr) {
		return;
	}
	ctx.ports.note_session->mark_turned();
	ctx.ports.note_edits->change_notes(ctx.ports.note_session->note_targets(), change);
}

/// @brief Change the selected row as @p change says.
void change_row(const MenuContext& ctx, project::RowParamChange change) {
	const std::optional<project::RowAddress> target = row_address(ctx);
	if (target.has_value() && ctx.ports.note_edits != nullptr) {
		ctx.ports.note_edits->change_row(*target, change);
	}
}

/// @brief Whether there is a note to edit: a held or remembered target with a note on it (a pad held where there is
///        no note, as the automation view's param editor holds one, is no note to edit).
bool has_note_target(const MenuContext& ctx) {
	if (ctx.ports.note_session == nullptr || ctx.ports.note_edits == nullptr) {
		return false;
	}
	const bind::NoteEdits& edits = *ctx.ports.note_edits;
	return std::ranges::any_of(ctx.ports.note_session->note_targets(),
	                           [&](const project::NoteSpan& target) { return edits.probability(target).has_value(); });
}

/// @brief Whether there is a row to edit: an audition held.
bool has_row_address(const MenuContext& ctx) {
	return ctx.ports.note_session != nullptr && ctx.ports.note_session->auditioning();
}

/// @brief One family's iterance: how it is read and written outright, and whether there is something to edit.
struct IteranceFamily {
	Iterance (*read)(const MenuContext& ctx);
	void (*write)(const MenuContext& ctx, Iterance value);
	bool (*has_target)(const MenuContext& ctx);
};

Iterance note_iterance_value(const MenuContext& ctx) {
	return Iterance::from_packed(note_read(ctx, [](const bind::NoteEdits& edits, project::NoteSpan target) {
		const std::optional<Iterance> iterance = edits.iterance(target);
		return iterance.has_value() ? std::optional{static_cast<int32_t>(iterance->packed())} : std::nullopt;
	}));
}
void note_iterance_write(const MenuContext& ctx, Iterance value) {
	change_notes(ctx, {.param = project::NoteParam::ITERANCE, .iterance = value});
}
Iterance row_iterance_value(const MenuContext& ctx) {
	return Iterance::from_packed(row_read(
	    ctx,
	    [](const bind::NoteEdits& edits, project::RowAddress target) {
		    const std::optional<Iterance> iterance = edits.row_iterance(target);
		    return iterance.has_value() ? std::optional{static_cast<int32_t>(iterance->packed())} : std::nullopt;
	    },
	    kNewRowIterance.packed()));
}
void row_iterance_write(const MenuContext& ctx, Iterance value) {
	change_row(ctx, {.param = project::RowParam::ITERANCE, .iterance = value});
}

constexpr IteranceFamily kNoteFamily{&note_iterance_value, &note_iterance_write, &has_note_target};
constexpr IteranceFamily kRowFamily{&row_iterance_value, &row_iterance_write, &has_row_address};

/// `IterancePreset::readCurrentValue` (`origin/main:src/deluge/gui/menu_item/note/iterance_preset.h`,
/// `origin/main:src/deluge/gui/menu_item/note_row/iterance_preset.h`): the target's iterance as a preset index.
int32_t get_iterance_preset(const IteranceFamily& family, const MenuContext& ctx) {
	return family.read(ctx).preset_index();
}

/// `IterancePreset::selectButtonPress()`'s own test (`origin/main:src/deluge/gui/menu_item/note/iterance_preset.h`,
/// `origin/main:src/deluge/gui/menu_item/note_row/iterance_preset.h`). `tables_3_spec.cpp`'s whole-tree sweep calls
/// every reachable node's `select_chain` with no port at all, so this answers false then.
bool iterance_is_custom(const IteranceFamily& family, const MenuContext& ctx) {
	return get_iterance_preset(family, ctx) == deluge::project::kCustomIterancePreset;
}

/// `IteranceDivisor::readCurrentValue`/`writeCurrentValue`
/// (`origin/main:src/deluge/gui/menu_item/note/iterance_divisor.h`,
/// `origin/main:src/deluge/gui/menu_item/note_row/iterance_divisor.h`).
/// @{
int32_t get_iterance_divisor(const IteranceFamily& family, const MenuContext& ctx) {
	const Iterance iterance = resolved_iterance(family.read(ctx));
	return std::clamp<int32_t>(iterance.divisor, 1, 8);
}
void set_iterance_divisor(const IteranceFamily& family, const MenuContext& ctx, int32_t value) {
	Iterance iterance = resolved_iterance(family.read(ctx));
	const int32_t mask =
	    (1 << value)
	    - 1; // `IteranceDivisor::writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/note/iterance_divisor.h`,
	         // `origin/main:src/deluge/gui/menu_item/note_row/iterance_divisor.h`)
	const int32_t new_steps = (static_cast<int32_t>(iterance.packed()) & 0xFF) & mask;
	family.write(ctx, Iterance{static_cast<uint8_t>(value), new_steps});
}
/// @}

/// `IteranceStepToggle::readCurrentValue`/`::writeCurrentValue`/`::isRelevant`
/// (`origin/main:src/deluge/gui/menu_item/note/iterance_step_toggle.h`,
/// `origin/main:src/deluge/gui/menu_item/note_row/iterance_step_toggle.h`), indexed by
/// @p index. `isRelevant` alone reads the **unconverted** iterance (it tests `deluge::project::kIteranceOff` directly,
/// which `resolved_iterance` would already have converted away) and alone returns false outright with nothing to edit
/// -- legacy's own no-note (`IteranceStepToggle::isRelevant` in
/// `origin/main:src/deluge/gui/menu_item/note/iterance_step_toggle.h`) / no-row (`IteranceStepToggle::isRelevant` in
/// `origin/main:src/deluge/gui/menu_item/note_row/iterance_step_toggle.h`) arm, transcribed here as the family's
/// `has_target`.
/// @{
int32_t iterance_step_get(const IteranceFamily& family, const MenuContext& ctx, int32_t index) {
	const Iterance iterance = resolved_iterance(family.read(ctx));
	return iterance.steps[static_cast<size_t>(index)] ? 1 : 0;
}
void iterance_step_set(const IteranceFamily& family, const MenuContext& ctx, int32_t index, int32_t value) {
	Iterance iterance = resolved_iterance(family.read(ctx));
	int32_t new_steps = static_cast<int32_t>(iterance.packed()) & 0xFF;
	if (value != 0) {
		new_steps |= (1 << index);
	}
	else {
		new_steps &= ~(1 << index);
	}
	family.write(ctx, Iterance{iterance.divisor, new_steps});
}
bool iterance_step_relevant(const IteranceFamily& family, const MenuContext& ctx, int32_t index) {
	// Legacy's own no-note/no-row arm (see this function's own doc): with nothing selected, every step is not
	// relevant -- not just index 0's "OFF" case. The whole-tree sweeps reach this with no port at all.
	if (!family.has_target(ctx)) {
		return false;
	}
	const Iterance iterance = family.read(ctx);
	return (iterance == deluge::project::kIteranceOff && index == 0) || iterance.divisor > index;
}
/// @}

} // namespace

// -------------------------------------------------------------------------------------------
// The two guards -- `note::SelectedNote::selectEncoderActionIsPermitted()`
// (`origin/main:src/deluge/gui/menu_item/note/selected_note.h`) and `note_row::SelectedNoteRow`'s twin
// (`origin/main:src/deluge/gui/menu_item/note_row/selected_note_row.h`).
// -------------------------------------------------------------------------------------------

bool permitted_note(const MenuContext& ctx) {
	if (has_note_target(ctx)) {
		return true;
	}
	deluge::base::notify::notice_text("Select Note"); // `origin/main:src/deluge/gui/menu_item/note/selected_note.h`
	return false;
}

bool permitted_row(const MenuContext& ctx) {
	if (has_row_address(ctx)) {
		return true;
	}
	deluge::base::notify::notice_text(
	    "Select Row"); // `origin/main:src/deluge/gui/menu_item/note_row/selected_note_row.h`
	return false;
}

// -------------------------------------------------------------------------------------------
// The three bespoke value texts, shared by both families.
// -------------------------------------------------------------------------------------------

/// A probability value split as the editors store it: the percentage in fives, and whether the note latches (a value
/// past `deluge::project::kProbabilityValueCount` carries the latch above its low seven bits).
struct ProbabilityShown {
	int32_t percent;
	bool latching;
};

ProbabilityShown probability_shown(int32_t value) {
	const bool latching = value > deluge::project::kProbabilityValueCount;
	return {.percent = (latching ? value & 127 : value) * 5, .latching = latching};
}

/// `Probability::getProbabilityValue` (`origin/main:src/deluge/gui/menu_item/note/probability.h`), and its two callers:
/// `renderInHorizontalMenu` (column: `"35%"`/`"35L"`) and `getNotificationValue`
/// (notification: `"35%"`/`"35% ltch"`). `note_row::Probability` is byte-identical
/// (`origin/main:src/deluge/gui/menu_item/note_row/probability.h`).
ValueText value_text_probability(const MenuContext&, int32_t value, ValueTextUse use, std::span<char> out) {
	if (use == ValueTextUse::Label) {
		return kValueTextFallback;
	}
	const auto [shown, latching] = probability_shown(value);

	char buffer[24];
	int written =
	    (use == ValueTextUse::Column)
	        ? std::snprintf(buffer, sizeof(buffer), "%d%s", static_cast<int>(shown), latching ? "L" : "%")
	        : std::snprintf(buffer, sizeof(buffer), "%d%%%s", static_cast<int>(shown), latching ? " ltch" : "");
	if (written <= 0) {
		return ValueText{};
	}
	return ValueText{write_text(std::string_view(buffer, static_cast<size_t>(written)), out), false};
}

/// `IterancePreset::get_iterance_display_value` (`origin/main:src/deluge/gui/menu_item/note/iterance_preset.h`):
/// `OFF`/`CUSTOM` are the leaf's own literals for the two values `deluge::project::kIterancePresets` has no row for;
/// every other value is `project::format_preset`'s label, `IterancePreset::get_iterance_display_value`'s table-lookup
/// half. `compact` chooses the column's `"%d:%d"` with the short first and last labels (`renderInHorizontalMenu`) over
/// the notification's `"%d of %d"` with the long ones (`getNotificationValue`). `note_row::IterancePreset` is
/// byte-identical (`origin/main:src/deluge/gui/menu_item/note_row/iterance_preset.h`).
ValueText value_text_iterance(const MenuContext&, int32_t value, ValueTextUse use, std::span<char> out) {
	if (use == ValueTextUse::Label) {
		return kValueTextFallback;
	}
	if (value == deluge::project::kIterancePresetOff) {
		return ValueText{write_text("OFF", out), false};
	}
	if (value == deluge::project::kCustomIterancePreset) {
		return ValueText{write_text("CUSTOM", out), false};
	}
	if (value < 1 || value > deluge::project::kIterancePresetCount) {
		return ValueText{};
	}
	const bool compact = use == ValueTextUse::Column;
	std::array<char, 20> buffer{};
	const size_t length = deluge::project::format_preset(value, buffer, "", compact ? ":" : " of ",
	                                                     compact ? Iterance::Label::SHORT : Iterance::Label::LONG);
	return ValueText{write_text(std::string_view(buffer.data(), length), out), false};
}

/// `Fill::renderInHorizontalMenu` (`origin/main:src/deluge/gui/menu_item/note/fill.h`): the column draws only
/// `"OFF"`/`"FILL"`, struck through on `NOT_FILL`. `Fill::getNotificationValue` and `InstrumentClipView::getFillString`
/// (`origin/main:src/deluge/gui/views/instrument_clip_view.cpp`) spell the notification's three values.
/// `note_row::Fill` is byte-identical (`origin/main:src/deluge/gui/menu_item/note_row/fill.h`).
ValueText value_text_fill(const MenuContext&, int32_t value, ValueTextUse use, std::span<char> out) {
	if (use == ValueTextUse::Label) {
		return kValueTextFallback;
	}
	if (use == ValueTextUse::Column) {
		const std::string_view text = kFillWords[value == std::to_underlying(deluge::project::FillMode::OFF)
		                                             ? std::to_underlying(deluge::project::FillMode::OFF)
		                                             : std::to_underlying(deluge::project::FillMode::FILL)];
		return ValueText{write_text(text, out), value == std::to_underlying(deluge::project::FillMode::NOT_FILL)};
	}
	const std::string_view text = value == std::to_underlying(deluge::project::FillMode::FILL)
	                                      || value == std::to_underlying(deluge::project::FillMode::NOT_FILL)
	                                  ? kFillWords[value]
	                                  : kFillWords[std::to_underlying(deluge::project::FillMode::OFF)];
	return ValueText{write_text(text, out), false};
}

size_t fill_names(const MenuContext& /*ctx*/, std::span<std::string_view> out) {
	const size_t count = std::min(kFillWords.size(), out.size());
	std::copy_n(kFillWords.begin(), count, out.begin());
	return count;
}

ValueText leaf_text_probability(const MenuContext&, int32_t value, ValueTextUse use, std::span<char> out) {
	if (use != ValueTextUse::Column) {
		return kValueTextFallback;
	}
	const auto [shown, latching] = probability_shown(value);
	char buffer[24];
	const int written =
	    std::snprintf(buffer, sizeof(buffer), "%d%%%s", static_cast<int>(shown), latching ? " (L)" : "");
	if (written <= 0) {
		return ValueText{};
	}
	return ValueText{write_text(std::string_view(buffer, static_cast<size_t>(written)), out), false};
}

ValueText leaf_text_fill(const MenuContext& ctx, int32_t value, ValueTextUse use, std::span<char> out) {
	return use == ValueTextUse::Column ? value_text_fill(ctx, value, ValueTextUse::Notification, out)
	                                   : kValueTextFallback;
}

ValueText leaf_text_iterance(const MenuContext& ctx, int32_t value, ValueTextUse use, std::span<char> out) {
	return use == ValueTextUse::Column ? value_text_iterance(ctx, value, ValueTextUse::Notification, out)
	                                   : kValueTextFallback;
}

// -------------------------------------------------------------------------------------------
// The note editor.
// -------------------------------------------------------------------------------------------

int32_t get_note_velocity(const MenuContext& ctx) {
	// `origin/main:src/deluge/gui/menu_item/note/velocity.h` `Velocity::readCurrentValue`
	return note_read(ctx,
	                 [](const bind::NoteEdits& edits, project::NoteSpan target) { return edits.velocity(target); });
}
void adjust_note_velocity(const MenuContext& ctx, int32_t offset) {
	// `origin/main:src/deluge/gui/menu_item/note/velocity.h` `Velocity::selectEncoderAction`
	change_notes(ctx, {.param = project::NoteParam::VELOCITY, .offset = offset});
}

int32_t get_note_probability(const MenuContext& ctx) {
	// `origin/main:src/deluge/gui/menu_item/note/probability.h` `Probability::readCurrentValue`
	return note_read(ctx,
	                 [](const bind::NoteEdits& edits, project::NoteSpan target) { return edits.probability(target); });
}
void adjust_note_probability(const MenuContext& ctx, int32_t offset) {
	// `origin/main:src/deluge/gui/menu_item/note/probability.h` `Probability::selectEncoderAction`
	change_notes(ctx, {.param = project::NoteParam::PROBABILITY, .offset = offset});
}

int32_t get_note_iterance(const MenuContext& ctx) {
	return get_iterance_preset(kNoteFamily, ctx);
}
void adjust_note_iterance(const MenuContext& ctx, int32_t offset) {
	// `origin/main:src/deluge/gui/menu_item/note/iterance_preset.h` `IterancePreset::selectEncoderAction`
	change_notes(ctx, {.param = project::NoteParam::ITERANCE, .offset = offset});
}
bool note_iterance_is_custom(const MenuContext& ctx) {
	return iterance_is_custom(kNoteFamily, ctx);
}

int32_t get_note_fill(const MenuContext& ctx) {
	// `origin/main:src/deluge/gui/menu_item/note/fill.h` `Fill::readCurrentValue`
	return note_read(ctx, [](const bind::NoteEdits& edits, project::NoteSpan target) {
		const std::optional<project::FillMode> fill = edits.fill(target);
		return fill.has_value() ? std::optional{static_cast<int32_t>(std::to_underlying(*fill))} : std::nullopt;
	});
}
void adjust_note_fill(const MenuContext& ctx, int32_t offset) {
	// `origin/main:src/deluge/gui/menu_item/note/fill.h` `Fill::selectEncoderAction`
	change_notes(ctx, {.param = project::NoteParam::FILL, .offset = offset});
}

int32_t get_note_iterance_divisor(const MenuContext& ctx) {
	return get_iterance_divisor(kNoteFamily, ctx);
}
void set_note_iterance_divisor(const MenuContext& ctx, int32_t value) {
	set_iterance_divisor(kNoteFamily, ctx, value);
}

#define DELUGE_ITERANCE_STEP_HOOKS(prefix, family, i, idx)                                                             \
	int32_t get_##prefix##_iterance_step_##i(const MenuContext& ctx) {                                                 \
		return iterance_step_get(family, ctx, idx);                                                                    \
	}                                                                                                                  \
	void set_##prefix##_iterance_step_##i(const MenuContext& ctx, int32_t value) {                                     \
		iterance_step_set(family, ctx, idx, value);                                                                    \
	}                                                                                                                  \
	bool relevant_##prefix##_iterance_step_##i(const MenuContext& ctx) {                                               \
		return iterance_step_relevant(family, ctx, idx);                                                               \
	}

DELUGE_ITERANCE_STEP_HOOKS(note, kNoteFamily, 1, 0)
DELUGE_ITERANCE_STEP_HOOKS(note, kNoteFamily, 2, 1)
DELUGE_ITERANCE_STEP_HOOKS(note, kNoteFamily, 3, 2)
DELUGE_ITERANCE_STEP_HOOKS(note, kNoteFamily, 4, 3)
DELUGE_ITERANCE_STEP_HOOKS(note, kNoteFamily, 5, 4)
DELUGE_ITERANCE_STEP_HOOKS(note, kNoteFamily, 6, 5)
DELUGE_ITERANCE_STEP_HOOKS(note, kNoteFamily, 7, 6)
DELUGE_ITERANCE_STEP_HOOKS(note, kNoteFamily, 8, 7)

// -------------------------------------------------------------------------------------------
// The note-row editor -- the same shape, on the selected row.
// -------------------------------------------------------------------------------------------

int32_t get_note_row_probability(const MenuContext& ctx) {
	// `origin/main:src/deluge/gui/menu_item/note_row/probability.h` `Probability::readCurrentValue`
	return row_read(
	    ctx, [](const bind::NoteEdits& edits, project::RowAddress target) { return edits.row_probability(target); },
	    kNewRowProbability);
}
void adjust_note_row_probability(const MenuContext& ctx, int32_t offset) {
	// `origin/main:src/deluge/gui/menu_item/note_row/probability.h` `Probability::selectEncoderAction`
	change_row(ctx, {.param = project::RowParam::PROBABILITY, .offset = offset});
}

int32_t get_note_row_iterance(const MenuContext& ctx) {
	return get_iterance_preset(kRowFamily, ctx);
}
void adjust_note_row_iterance(const MenuContext& ctx, int32_t offset) {
	// `origin/main:src/deluge/gui/menu_item/note_row/iterance_preset.h` `IterancePreset::selectEncoderAction`
	change_row(ctx, {.param = project::RowParam::ITERANCE, .offset = offset});
}
bool note_row_iterance_is_custom(const MenuContext& ctx) {
	return iterance_is_custom(kRowFamily, ctx);
}

int32_t get_note_row_fill(const MenuContext& ctx) {
	// `origin/main:src/deluge/gui/menu_item/note_row/fill.h` `Fill::readCurrentValue`
	return row_read(
	    ctx,
	    [](const bind::NoteEdits& edits, project::RowAddress target) {
		    const std::optional<project::FillMode> fill = edits.row_fill(target);
		    return fill.has_value() ? std::optional{static_cast<int32_t>(std::to_underlying(*fill))} : std::nullopt;
	    },
	    kNewRowFill);
}
void adjust_note_row_fill(const MenuContext& ctx, int32_t offset) {
	// `origin/main:src/deluge/gui/menu_item/note_row/fill.h` `Fill::selectEncoderAction`
	change_row(ctx, {.param = project::RowParam::FILL, .offset = offset});
}

int32_t get_note_row_iterance_divisor(const MenuContext& ctx) {
	return get_iterance_divisor(kRowFamily, ctx);
}
void set_note_row_iterance_divisor(const MenuContext& ctx, int32_t value) {
	set_iterance_divisor(kRowFamily, ctx, value);
}

DELUGE_ITERANCE_STEP_HOOKS(note_row, kRowFamily, 1, 0)
DELUGE_ITERANCE_STEP_HOOKS(note_row, kRowFamily, 2, 1)
DELUGE_ITERANCE_STEP_HOOKS(note_row, kRowFamily, 3, 2)
DELUGE_ITERANCE_STEP_HOOKS(note_row, kRowFamily, 4, 3)
DELUGE_ITERANCE_STEP_HOOKS(note_row, kRowFamily, 5, 4)
DELUGE_ITERANCE_STEP_HOOKS(note_row, kRowFamily, 6, 5)
DELUGE_ITERANCE_STEP_HOOKS(note_row, kRowFamily, 7, 6)
DELUGE_ITERANCE_STEP_HOOKS(note_row, kRowFamily, 8, 7)
#undef DELUGE_ITERANCE_STEP_HOOKS

} // namespace deluge::ui::scenes::menu::nodes

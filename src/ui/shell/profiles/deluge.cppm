module;
#include "libdeluge/board.h"

export module deluge.ui.shell.profiles.deluge;
import std.compat;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.style;
export import deluge.ui.shell.profile;

export namespace deluge::ui::shell {

/// The real Deluge board literal: 18×8 pads (16+2 sidebar columns), 4×9 buttons, 6 encoders, 1 OLED 128×48
/// visible_top 5.
extern const DelugeBoard kDelugeBoard;

/// Deluge button matrix: 4 rows × 9 columns, indexed [y * 9 + x].
extern const std::span<const ButtonId> kDelugeButtonMatrix;

/// Deluge LED indices by ButtonId: x + y*9 for each button with an LED (e.g., Play at (8,3) → 35),
/// -1 for encoder buttons (SelectEnc, TempoEnc, XEnc, YEnc, ModEnc0, ModEnc1).
/// Contract: LedId values = ButtonId values per ui/shell/leds.cppm.
extern const std::span<const int8_t> kDelugeLedByButton;

/// Deluge encoder order: libdeluge index → EncoderRole (0=Vertical, 1=Horizontal, 2=Tempo, 3=Select, 4=GoldUpper,
/// 5=GoldLower).
extern const std::span<const widgets::core::EncoderRole> kDelugeEncoders;

/// Deluge encoder kinds: EncoderRole → EncoderKind (Detented or Accelerating).
extern const std::span<const EncoderKind> kDelugeEncoderKinds;

/// Deluge OLED roles: display index → SurfaceRole (one Main panel).
extern const std::span<const SurfaceRole> kDelugeOledRoles;

/// Deluge OLED styles: display index → Style* (one 48-row style).
extern const std::span<const widgets::core::Style* const> kDelugeOledStyles;

/// The Deluge's frame period for frame-driven scenes (`ShellConfig::frame_ms`), in milliseconds: the period the "ui
/// tick" job runs the graphics routine on (`app/entry.cpp`), about 66 Hz.
inline constexpr uint32_t kGraphicsRoutineMs = 15;

/// The Deluge's quadrature edges per detent click of its black encoders (`LoweringConfig::edges_per_detent`): one
/// cycle of four.
inline constexpr uint8_t kDelugeEdgesPerDetent = 4;

/// The board profile for the Deluge: button matrix, LED map, encoders, styles, and shortcuts.
/// @return The profile, viewing static storage.
const BoardProfile& deluge_profile();

} // namespace deluge::ui::shell

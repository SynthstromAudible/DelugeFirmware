/// @file
/// @brief The palette: the named colors the whole UI shares, and three named sets (`pastel`, `kelly`, `wad`).
///
/// Its own module, not a partition of `deluge.ui.gfx.color`, so an edit to the palette rebuilds only the files that
/// name a color from it.

export module deluge.ui.gfx.palette;

import std;

export import deluge.ui.gfx.color;

export namespace deluge::ui::gfx::colors {

// Standard palette, with some modifications for the deluge (see _full)
inline constexpr Color black = Color::monochrome(0);
inline constexpr Color grey = Color::monochrome(7);
inline constexpr Color white_full = Color::monochrome(255);
inline constexpr Color white = white_full.dim();
inline constexpr Color red = Color(255, 0, 0);
inline constexpr Color red_dull = Color(60, 15, 15);
inline constexpr Color red_orange = Color(255, 64, 0);
inline constexpr Color orange = Color(255, 128, 0);
inline constexpr Color yellow_orange = Color(255, 160, 0);
inline constexpr Color yellow = Color(255, 255, 0);
inline constexpr Color lime = Color(128, 255, 0);
inline constexpr Color green = Color(0, 255, 0);
inline constexpr Color turquoise = Color(0, 255, 128);
inline constexpr Color cyan_full = Color(0, 255, 255);
inline constexpr Color cyan = Color(0, 128, 128);
inline constexpr Color darkblue = Color(0, 128, 255);
inline constexpr Color blue = Color(0, 0, 255);
inline constexpr Color purple = Color(128, 0, 255);
inline constexpr Color magenta_full = Color(255, 0, 255);
inline constexpr Color magenta = Color(128, 0, 128);
inline constexpr Color magenta_dull = Color(60, 15, 60);
inline constexpr Color pink_full = Color(255, 128, 128);
inline constexpr Color pink = Color(255, 44, 50);
inline constexpr Color amber = Color(255, 48, 0);

// These colours are used globally by the deluge
inline constexpr Color disabled = colors::red;
inline constexpr Color group_enabled = colors::green;
inline constexpr Color enabled = Color(0, 255, 6);
inline constexpr Color muted = colors::yellow_orange;
inline constexpr Color midi_command = Color(255, 80, 120);
inline constexpr Color midi_no_command = Color::monochrome(60);
inline constexpr Color selected_drum = Color(30, 30, 10);

/// @brief The nine colours a pad-colour setting chooses from, indexed by the value the setting stores
///        (`FlashStorage::PadColour`: red, green, blue, yellow, cyan, magenta, amber, white, pink).
inline constexpr std::array<Color, 9> kPadChoices = {red,     enabled, blue,  yellow_orange, cyan,
                                                     magenta, amber,   white, pink};

namespace pastel {
inline constexpr Color orange = Color(221, 72, 13);
inline constexpr Color yellow = Color(170, 182, 0);
inline constexpr Color green = Color(85, 182, 72);
inline constexpr Color blue = Color(51, 109, 145);
inline constexpr Color pink = Color(144, 72, 91);

// Custom Tail colours for Performance View by @seangoodvibes
inline constexpr Color orangeTail = Color(46, 16, 2);
inline constexpr Color pinkTail = Color(37, 15, 37);
} // namespace pastel

/**
 * @brief These are from "Twenty-two Colours of Maximum Contrast" by Kelly
 * @see http://www.iscc-archive.org/pdf/PC54_1724_001.pdf
 *
 */
namespace kelly {
inline constexpr Color vivid_yellow = Color(255, 179, 0);
inline constexpr Color strong_purple = Color(128, 62, 117);
inline constexpr Color vivid_orange = Color(255, 104, 0);
inline constexpr Color very_light_blue = Color(166, 189, 215);
inline constexpr Color vivid_red = Color(193, 0, 32);
inline constexpr Color grayish_yellow = Color(206, 162, 98);
inline constexpr Color medium_gray = Color(129, 112, 102);

// these aren't good for people with defective colour vision:
inline constexpr Color vivid_green = Color(0, 125, 52);
inline constexpr Color strong_purplish_pink = Color(246, 118, 142);
inline constexpr Color strong_blue = Color(0, 83, 138);
inline constexpr Color strong_yellowish_pink = Color(255, 122, 92);
inline constexpr Color strong_violet = Color(83, 55, 122);
inline constexpr Color vivid_orange_yellow = Color(255, 142, 0);
inline constexpr Color strong_purplish_red = Color(179, 40, 81);
inline constexpr Color vivid_greenish_yellow = Color(244, 200, 0);
inline constexpr Color strong_reddish_brown = Color(127, 24, 13);
inline constexpr Color vivid_yellowish_green = Color(147, 170, 0);
inline constexpr Color deep_yellowish_brown = Color(89, 51, 21);
inline constexpr Color vivid_reddish_orange = Color(241, 58, 19);
inline constexpr Color dark_olive_green = Color(35, 44, 22);
} // namespace kelly

/**
 * @brief These are from the "WAD" colour palette
 * @see https://alumni.media.mit.edu/~wad/colour/palette.html
 *
 */
namespace wad {
inline constexpr Color black = Color(0, 0, 0);
inline constexpr Color dark_gray = Color(87, 87, 87);
inline constexpr Color red = Color(173, 35, 35);
inline constexpr Color blue = Color(42, 75, 215);
inline constexpr Color green = Color(29, 105, 20);
inline constexpr Color brown = Color(129, 74, 25);
inline constexpr Color purple = Color(129, 38, 192);
inline constexpr Color light_gray = Color(160, 160, 160);
inline constexpr Color light_green = Color(129, 197, 122);
inline constexpr Color light_blue = Color(157, 175, 255);
inline constexpr Color cyan = Color(41, 208, 208);
inline constexpr Color orange = Color(255, 146, 51);
inline constexpr Color yellow = Color(255, 238, 51);
inline constexpr Color tan = Color(233, 222, 187);
inline constexpr Color pink = Color(255, 205, 243);
inline constexpr Color white = Color(255, 255, 255);

} // namespace wad

} // namespace deluge::ui::gfx::colors

export module deluge.ui.views.oled.engines;
import std.compat;
import deluge.ui.widgets.core.peaks;
import deluge.ui.widgets.oled.cycles;
import deluge.ui.widgets.oled.fields;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.graphs;
import deluge.ui.widgets.oled.objects;

/// @file
/// @brief The engine overviews: a sound's engine drawn as what it is doing, under the title. Each is a composition of
///        the cycles, fields, graphs, objects and marks widgets from plain data an engine's drawing function made; no
///        view computes a sample.

export namespace deluge::ui::views::oled {

/// @brief Two oscillators, one over the other, each over its unwarped reference: the float warp engine, COMPLEX.
struct CyclePairOverview {
	std::string_view title;
	std::string_view note;
	widgets::oled::CycleRow top;
	widgets::oled::CycleRow bottom;
};
void cycle_pair_overview(widgets::oled::OledFrame& f, const CyclePairOverview& d);

/// @brief One wide cycle over its reference: the subtractive and ring-mod engines.
struct CycleOverview {
	std::string_view title;
	std::string_view note;
	std::span<const float> live;      ///< What it plays: solid.
	std::span<const float> reference; ///< What it would play unshaped: dotted. Empty draws none.
};
void cycle_overview(widgets::oled::OledFrame& f, const CycleOverview& d);

/// @brief The Wavetable FM grid: who modulates whom.
struct OpGridOverview {
	std::string_view title;
	widgets::oled::OpGrid grid;
};
void op_grid_overview(widgets::oled::OledFrame& f, const OpGridOverview& d);

/// @brief Operators as boxes: the classic FM engine, DX7.
struct OpBoxesOverview {
	std::string_view title;
	std::string_view note;
	widgets::oled::OpBoxes boxes;
};
void op_boxes_overview(widgets::oled::OledFrame& f, const OpBoxesOverview& d);

/// @brief A wavetable as a ridgeline with its read path: a Wavetable FM op, the warp engine's table shapes, the
///        classic wavetable oscillator.
struct TableOverview {
	std::string_view title;
	std::string_view note;
	widgets::oled::TableFrames table;
	std::span<const widgets::oled::ReadPoint> read;
};
void table_overview(widgets::oled::OledFrame& f, const TableOverview& d);

/// @brief Which drawing a resonator's kind gets.
enum class ResonatorDrawing : uint8_t {
	String, ///< The string between its bridges, struck and heard.
	Object, ///< The object its STRUCTURE models (Modal).
	Bowed,  ///< The Helmholtz corner inside its lens.
	Body,   ///< The four delay lines as rails.
};

/// @brief The float resonator, drawn per kind; only the fields its drawing reads matter.
struct ResonatorOverview {
	std::string_view title;
	std::string_view note;
	ResonatorDrawing drawing;
	std::span<const float> displacement; ///< String, Bowed.
	std::span<const float> lens;         ///< Bowed.
	widgets::oled::StringEnds ends;      ///< String, Bowed.
	widgets::oled::ObjectPose pose;      ///< Object.
	widgets::oled::DelayRails rails;     ///< Body.
};
void resonator_overview(widgets::oled::OledFrame& f, const ResonatorOverview& d);

/// @brief A sample's waveform with where each voice is in it.
struct SampleOverview {
	std::string_view title;
	std::span<const widgets::core::PeakCol> peaks;
	std::span<const float> positions; ///< 0..1, `positions[0]` the newest.
};
void sample_overview(widgets::oled::OledFrame& f, const SampleOverview& d);

/// @brief One row of the PHYSICAL engine: a string, or an object.
struct PhysicalRow {
	bool object;                         ///< Draw `pose`, else `displacement` as a string.
	std::span<const float> displacement; ///< The string, bridge to bridge.
	widgets::oled::ObjectPose pose;      ///< The object.
};

/// @brief The PHYSICAL engine's two resonators, labelled "1" and "2"; when `chain`, the first feeds the second.
struct PhysicalOverview {
	std::string_view title;
	std::string_view note;
	PhysicalRow top;
	PhysicalRow bottom;
	bool chain;
};
void physical_overview(widgets::oled::OledFrame& f, const PhysicalOverview& d);

} // namespace deluge::ui::views::oled

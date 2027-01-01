export module deluge.ui.widgets.grid.slides;
import std.compat;
import deluge.ui.gfx.grid.tween;
import deluge.ui.widgets.core.frame_context;
export import deluge.ui.widgets.grid.frame;
export import deluge.ui.widgets.grid.scroll_transition;
export import deluge.ui.widgets.grid.zoom_transition;

/// @file
/// @brief A view's horizontal scroll and zoom slides over its main pads, from the pads as they last settled.

export namespace deluge::ui::widgets::grid {

/// @brief A view's scroll and zoom slides. An input that moved the view asks for one (`ask_scroll`, `ask_zoom`); the
///        next frame starts it from the main pads as they last settled (`step`), each frame then paints its step until
///        its time runs out, and the view paints itself again (`settle`), which is also what the next slide starts
///        from. While one runs (`running`) the view takes no horizontal turn.
class Slides {
public:
	/// @brief A scroll asked for: +1 @p direction when the view moved right; @p squares the squares it moved (0: all).
	constexpr void ask_scroll(int8_t direction, uint8_t squares = 0) {
		pending_ = Pending{.kind = Pending::Kind::Scroll, .direction = direction, .squares = squares};
	}
	/// @brief A zoom asked for, between the levels and about the pin square @p params names.
	constexpr void ask_zoom(gfx::grid::ZoomParams params) {
		pending_ = Pending{.kind = Pending::Kind::Zoom, .zoom = params};
	}
	/// @brief Whether a slide is asked for or running.
	[[nodiscard]] constexpr bool running() const {
		return pending_.kind != Pending::Kind::None || scroll_.active || zoom_.active;
	}
	/// @brief The slide asked for or running ends at once, as its last step would.
	constexpr void finish() {
		pending_ = Pending{};
		scroll_.active = false;
		zoom_.active = false;
	}
	/// @brief Nothing settled to slide from: the view opens afresh.
	constexpr void forget() { shown_.reset(); }

	/// @brief The frame's slide: the one asked for started from the pads as they settled, with @p paint drawing the
	///        new view into its target; then the running slide's step painted over @p main's region of @p f.
	/// @tparam Paint `void(GridFrame&)`, painting the view into a frame whose corner is @p main's.
	// TODO(c++26): take std::function_ref<…> once the device's libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1 does
	// not).
	/// @return Whether a slide painted this frame; when not, the caller settles the view (`settle`).
	template <typename Paint>
	constexpr bool step(GridFrame& f, gfx::grid::Rect main, Paint&& paint) {
		if (const Pending p = std::exchange(pending_, Pending{});
		    p.kind != Pending::Kind::None && shown_.has_value() && shown_->dims() == dims_of(main)) {
			gfx::grid::PadGrid& to = p.kind == Pending::Kind::Scroll
			                             ? begin_scroll(scroll_, *shown_, p.direction, f.now_ms(), p.squares)
			                             : begin_zoom(zoom_, *shown_, p.zoom, f.now_ms());
			GridFrame bare = root_grid_frame(to, f.ctx, core::InputMask::none(), nullptr, nullptr, true);
			std::forward<Paint>(paint)(bare);
		}
		bool slid = false;
		if (scroll_.active || zoom_.active) {
			f.region(main, [&](GridFrame& m) {
				slid = scroll_.active ? scroll_transition(m, scroll_) : zoom_transition(m, zoom_);
			});
		}
		return slid;
	}

	/// @brief The view painted by @p paint over @p main's region of @p f, and kept as what the next slide starts from.
	/// @tparam Paint As `step`'s.
	// TODO(c++26): take std::function_ref<…> once the device's libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1 does
	// not).
	template <typename Paint>
	constexpr void settle(GridFrame& f, gfx::grid::Rect main, Paint&& paint) {
		f.region(main, [&](GridFrame& m) {
			std::forward<Paint>(paint)(m);
			const gfx::grid::GridDimensions dims = dims_of(main);
			shown_.emplace(dims);
			for (uint8_t y = 0; y < dims.rows; y++) {
				for (uint8_t x = 0; x < dims.main_cols; x++) {
					shown_->set(x, y, m.peek(x, y));
				}
			}
		});
	}

private:
	struct Pending {
		enum class Kind : uint8_t { None, Scroll, Zoom };
		Kind kind = Kind::None;
		int8_t direction = 1; ///< Scroll: +1 when the view moved right
		uint8_t squares = 0;  ///< Scroll: the squares it moved, 0 for all
		gfx::grid::ZoomParams zoom{};
	};
	[[nodiscard]] constexpr static gfx::grid::GridDimensions dims_of(gfx::grid::Rect r) {
		return {.main_cols = static_cast<uint8_t>(r.w), .sidebar_cols = 0, .rows = static_cast<uint8_t>(r.h)};
	}

	Pending pending_{};
	std::optional<gfx::grid::PadGrid> shown_;
	ScrollTransition scroll_;
	ZoomTransition zoom_;
};

} // namespace deluge::ui::widgets::grid

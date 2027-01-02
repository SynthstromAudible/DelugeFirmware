export module deluge.ui.shell.shell:mirror;
import std.compat;
export import deluge.ui.shell.surfaces;

export namespace deluge::ui::shell {

/// @brief A sink for the `Main` OLED surface's bytes, wired by the firmware to the remote display
///        over MIDI SysEx (`app/remote_display.h`). `nullptr` (the default) means no mirror is wired -- the case for
///        every board and every test that never calls `Shell::set_mirror`.
/// @param bytes The panel's 1bpp page-major framebuffer, as `OledSurface::canvas.bytes()`.
/// @param w     Panel width in pixels.
/// @param h     Panel height in pixels.
using MirrorSink = void (*)(std::span<const uint8_t> bytes, uint16_t w, uint16_t h);

/// @brief Mirrors the `Main` surface's blits out over `sink`, throttled to at most one send per
///        `min_interval_ms`.
///
/// The shell knows no MIDI cable, so it holds the sink to an unconditional 100 ms floor between
/// sends; the sink adds its own wait while its cable's send buffer is full.
///
/// A frame that arrives inside the throttle window is not lost: a blit that lands before `min_interval_ms`
/// has elapsed is remembered as `pending` (referencing the surface's own framebuffer storage, which
/// `SurfaceSet` never reallocates, so nothing is copied) and `Shell::flush` retries it every tick
/// via `retry()` until the interval passes -- so a later blit arriving before that retry simply
/// updates which frame `pending` points at, and the *latest* one is what eventually goes out.
struct Mirror {
	/// The sink to mirror through; `nullptr` means "not wired".
	MirrorSink sink = nullptr;
	/// The throttle floor between sends.
	uint32_t min_interval_ms = 100;
	/// The clock the last mirrored frame actually went out at; meaningless until `sent_once`.
	uint32_t last_sent_ms = 0;
	/// Whether a frame has ever gone out -- so the very first blit is never held back waiting on
	/// an interval measured from a `last_sent_ms` that is really just its zero-initialized default.
	bool sent_once = false;
	/// Whether a blit arrived inside the throttle window and is still owed a send.
	bool pending = false;
	/// The most recently blitted frame, while `pending` -- a view over `OledSurface::canvas`'s own
	/// storage (stable for the `SurfaceSet`'s lifetime), not a copy.
	std::span<const uint8_t> pending_bytes;
	uint16_t pending_w = 0, pending_h = 0;

	/// @brief Record that \p s was just blitted: send immediately if the throttle has elapsed,
	///        otherwise remember it as `pending` for `retry()`.
	/// @param s      The surface that was just blitted; the caller filters to `SurfaceRole::Main`
	///               (the remote display mirrors the one main panel, not every OLED a board might have).
	/// @param now_ms The tick's wall clock.
	constexpr void after_blit(const OledSurface& s, uint32_t now_ms) {
		if (sink == nullptr) {
			return;
		}
		if (due(now_ms)) {
			send(s.canvas.bytes(), s.geometry.width, s.geometry.height, now_ms);
			return;
		}
		// Held back by the throttle: remember it (overwriting any earlier pending frame -- only
		// the latest matters) rather than dropping it, so `retry()` can still deliver it.
		pending = true;
		pending_bytes = s.canvas.bytes();
		pending_w = s.geometry.width;
		pending_h = s.geometry.height;
	}

	/// @brief If a frame is pending and the throttle interval has now elapsed, send it.
	///
	/// Called every tick regardless of whether anything blitted this tick: the deferred frame must
	/// still reach the mirror once its deadline passes, even with no new render to trigger
	/// `after_blit` again.
	/// @param now_ms The tick's wall clock.
	constexpr void retry(uint32_t now_ms) {
		if (!pending || sink == nullptr || !due(now_ms)) {
			return;
		}
		send(pending_bytes, pending_w, pending_h, now_ms);
	}

	/// @brief When `retry()` should next be tried, for `Shell::next_wake()`.
	/// @return The deadline, or `std::nullopt` while nothing is pending.
	[[nodiscard]] constexpr std::optional<uint32_t> next_deadline() const {
		if (!pending) {
			return std::nullopt;
		}
		return sent_once ? last_sent_ms + min_interval_ms : last_sent_ms;
	}

private:
	/// @brief Has the throttle interval elapsed (or never applied)?
	[[nodiscard]] constexpr bool due(uint32_t now_ms) const {
		return !sent_once || now_ms - last_sent_ms >= min_interval_ms;
	}

	constexpr void send(std::span<const uint8_t> bytes, uint16_t w, uint16_t h, uint32_t now_ms) {
		sink(bytes, w, h);
		last_sent_ms = now_ms;
		sent_once = true;
		pending = false;
	}
};

} // namespace deluge::ui::shell

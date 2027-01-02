module;
/// @file
/// @brief Encoder acceleration: how fast a turn moves a value, from how quickly the turns come. One curve,
///        shared by the shell's knobs and the menu's horizontal pages, as main's encoders shared it
///        (`origin/main:src/deluge/hid/encoders.h`).

export module deluge.ui.widgets.core.encoder_acceleration;
import std.compat;

export namespace deluge::ui::widgets::core {

class EncoderAcceleration {
public:
	struct Tuning {
		// - acceleration and inertia (1 - acceleration) control how fast the knob speeds up
		// - speedScale controls how we go from "raw speed" to speed used as offset multiplier
		// - min and max speed clamp the max effective speed
		//
		// current values have been tuned to be slow enough to feel easy to control, but fast
		// enough to go from 0 to 50 with one fast turn of the encoder. speedScale and min/max
		// could potentially be user-configurable in a small range.
		double acceleration = 0.1;
		double speed_scale = 0.15;
		double min_multiplier = 1.0;
		double max_multiplier = 3.0;
		double reset_after = 0.3;
	};

	constexpr double advance(int32_t offset, double time) { return advance(offset, time, Tuning{}); }
	constexpr double advance(int32_t offset, double time, Tuning tuning) {
		const double elapsed = time - last_time_;
		if (elapsed >= tuning.reset_after || elapsed < 0.0 || (offset > 0) != (last_offset_ > 0)) {
			// too much time passed, or the knob direction changed, reset the speed
			speed_ = 0.0;
			carried_hundredths_ = 0;
		}
		else if (elapsed > 0.0) {
			// moving in the same direction, update speed
			speed_ = speed_ * (1.0 - tuning.acceleration) + tuning.acceleration / elapsed;
		}
		// last_time and last_offset keep track of our time and direction. Only the sign of the offset
		// matters: fast rotation mixes single- and multi-tick batches in the same direction.
		last_time_ = time;
		last_offset_ = offset;
		return std::clamp(speed_ * tuning.speed_scale, tuning.min_multiplier, tuning.max_multiplier);
	}
	/// @brief @p offset accelerated at @p time, capped at @p cap_hundredths (200 = 2.00x): at a cap that is no whole
	/// number the hundredths left over carry to the next turn (1.50x alternates one step and two); below the cap the
	/// product is truncated, as `advance`'s users truncate it.
	/// @param tuning The profile; its `max_multiplier` is the cap's.
	constexpr int32_t scaled_offset(int32_t offset, double time, Tuning tuning, uint16_t cap_hundredths) {
		tuning.max_multiplier = cap_hundredths / 100.0;
		const double multiplier = advance(offset, time, tuning);
		if (multiplier == tuning.max_multiplier) {
			const int32_t hundredths = (offset * cap_hundredths) + carried_hundredths_;
			carried_hundredths_ = hundredths % 100;
			return hundredths / 100;
		}
		carried_hundredths_ = 0;
		return static_cast<int32_t>(offset * multiplier);
	}
	constexpr void reset() { *this = {}; }

private:
	double speed_ = 0.0;
	double last_time_ = 0.0;
	int32_t carried_hundredths_ = 0;
	int32_t last_offset_ = 0;
};

/// @brief The gold knobs': one step per edge on a deliberate turn, a 35 ms gap clearing a fast spin's speed, and a 2x
/// cap, so a fast sweep from a centre to a limit takes at least 32 edges (main #5391).
inline constexpr EncoderAcceleration::Tuning kGoldEncoderAcceleration{
    .speed_scale = 0.07, .max_multiplier = 2.0, .reset_after = 0.035};
inline constexpr EncoderAcceleration::Tuning kHorizontalMenuAcceleration{.max_multiplier = 5.0};

} // namespace deluge::ui::widgets::core

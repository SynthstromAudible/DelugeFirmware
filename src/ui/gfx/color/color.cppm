/// @file
/// @brief `Color`: one pad's three 8-bit channels, the hue wheels, and the derivations the views draw with.

export module deluge.ui.gfx.color:color;
import std.compat;

import deluge.base.numeric.bits;

export namespace deluge::ui::gfx {

/// @brief A pad's color: three 8-bit channels, R G B in that order and nothing else (the pads' wire format).
class Color {
public:
	/// The type of each channel.
	using channel_type = uint8_t;

	/// The smallest value a channel holds; for std::clamp<>(value, kChannelMin, kChannelMax).
	static constexpr auto kChannelMin = std::numeric_limits<channel_type>::min();

	/// The largest value a channel holds; for std::clamp<>(value, kChannelMin, kChannelMax).
	static constexpr auto kChannelMax = std::numeric_limits<channel_type>::max();

	/// Red channel
	channel_type r = 0;

	/// Green channel
	channel_type g = 0;

	/// Blue channel
	channel_type b = 0;

	/// @brief A grey (white at 255) of @p brightness.
	/// @param brightness Every channel's value.
	/// @return The grey.
	static constexpr Color monochrome(uint8_t brightness) {
		return Color{.r = brightness, .g = brightness, .b = brightness};
	}

	/// @brief The fully saturated color at @p hue on the wheel.
	/// @param hue Position on the wheel; 192 is one turn.
	/// @return The color.
	static Color from_hue(int32_t hue);

	/// @brief The pastel color at @p hue on the wheel.
	/// @param hue Position on the wheel; 192 is one turn.
	/// @return The color.
	static Color from_hue_pastel(int32_t hue);

	/// @brief A color made by applying @p transform_fn to each channel.
	/// @tparam UnaryOp Callable taking and returning a channel_type.
	/// @param transform_fn Applied to R, G and B in turn.
	/// @return The new color.
	template <typename UnaryOp>
	requires std::is_invocable_r_v<channel_type, UnaryOp, channel_type>
	[[nodiscard]] constexpr Color transform(UnaryOp transform_fn) const {
		return Color(transform_fn(r), transform_fn(g), transform_fn(b));
	}

	/// @brief The derived color views draw a note's tail in.
	/// @return The tail color.
	[[nodiscard]] constexpr Color for_tail() const {
		const uint32_t average_brightness = static_cast<uint32_t>(r) + g + b;
		return transform([average_brightness](channel_type channel) {
			return static_cast<channel_type>(((static_cast<int32_t>(channel) * 21 + average_brightness) * 120) >> 14);
		});
	}

	/// @brief The derived color views draw a blur in.
	/// @return The blur color.
	[[nodiscard]] constexpr Color for_blur() const {
		const uint32_t average_brightness = (static_cast<uint32_t>(r) * 5) + (g * 9) + (b * 9);
		return transform([average_brightness](channel_type channel) {
			return static_cast<channel_type>(((static_cast<uint32_t>(channel) * 5) + average_brightness) >> 5);
		});
	}

	/// @brief The channel-wise average of two colors.
	/// @param color_a The first color.
	/// @param color_b The second color.
	/// @return Each channel the mean of the two, rounded down.
	static constexpr Color average(Color color_a, Color color_b) {
		return transform2(color_a, color_b, [](channel_type channel_a, channel_type channel_b) {
			const auto average = (static_cast<uint32_t>(channel_a) + static_cast<uint32_t>(channel_b)) / 2;
			return static_cast<channel_type>(std::clamp<uint32_t>(average, 0, kChannelMax));
		});
	}

	/// @brief The color dimmed by halving each channel @p level times.
	/// @param level How many halvings (up to 8).
	/// @return The dimmed color.
	[[nodiscard]] constexpr Color dim(uint8_t level = 1) const {
		return transform([level](channel_type channel) { return static_cast<channel_type>(channel >> level); });
	}

	/// @brief The color dulled: each channel clamped to [5, 50].
	/// @return The dulled color.
	[[nodiscard]] constexpr Color dull() const {
		return transform([](channel_type channel) { return std::clamp<channel_type>(channel, 5, 50); });
	}

	/// @brief The color greyed out toward its own brightness.
	/// @param proportion How far toward grey, out of 0x808080.
	/// @return The greyed color.
	[[nodiscard]] constexpr Color grey_out(int32_t proportion) const {
		const uint32_t total = static_cast<uint32_t>(r) + g + b; // max 765
		return transform([proportion, total](channel_type channel) {
			const auto value = deluge::base::numeric::rshift_round(
			    (static_cast<uint32_t>(channel) * static_cast<uint32_t>(0x808080 - proportion))
			        + (static_cast<int32_t>(total) * (proportion >> 5)),
			    23);
			return static_cast<channel_type>(std::clamp<uint32_t>(value, 0, kChannelMax));
		});
	}

	/// @brief A blend of two colors: @p index is a slider from @p source_b (0) to @p source_a (65535).
	/// @param source_a The first color.
	/// @param source_b The second color.
	/// @param index The weight of @p source_a, out of 65536.
	/// @return The blend.
	[[nodiscard]] static constexpr Color blend(Color source_a, Color source_b, uint16_t index) {
		return transform2(source_a, source_b, [index](channel_type channel_a, channel_type channel_b) {
			return blend_channel(channel_a, channel_b, index);
		});
	}

	/// @brief A blend of two colors, each with its own weight.
	/// @param source_a The first color.
	/// @param source_b The second color.
	/// @param index_a The weight of @p source_a, out of 65536.
	/// @param index_b The weight of @p source_b, out of 65536.
	/// @return The blend.
	[[nodiscard]] static constexpr Color blend2(Color source_a, Color source_b, uint32_t index_a, uint32_t index_b) {
		return transform2(source_a, source_b, [index_a, index_b](channel_type channel_a, channel_type channel_b) {
			return blend_channel2(channel_a, channel_b, index_a, index_b);
		});
	}

	bool operator==(Color const&) const = default;

	/// @brief Channel @p idx, R G B in that order.
	/// @param idx 0, 1 or 2.
	/// @return The channel.
	constexpr channel_type& operator[](size_t idx) {
		switch (idx) {
		case 0:
			return r;
		case 1:
			return g;
		case 2:
			return b;
		default:
			std::unreachable();
		}
	}

	/// @brief The channel count, for operator[], begin() and end().
	/// @return 3.
	static constexpr size_t size() { return 3; }

	/// @brief The first channel, iterated as a three-byte range.
	/// @warning Relies on the layout: three channel_type members, nothing between them.
	/// @return The red channel.
	constexpr channel_type* begin() { return &this->r; }

	/// @brief One past the last channel.
	/// @warning Relies on the layout: three channel_type members, nothing between them.
	/// @return One past the blue channel.
	constexpr channel_type* end() { return (&this->b + 1); }

	/// @brief A color made by applying @p transform_fn to the matching channels of two colors.
	/// @tparam BinaryOp Callable taking two channel_type values and returning one.
	/// @param color_a The first color.
	/// @param color_b The second color.
	/// @param transform_fn Applied to (R, R), (G, G) and (B, B).
	/// @return The new color.
	template <typename BinaryOp>
	requires std::is_invocable_r_v<channel_type, BinaryOp, channel_type, channel_type>
	static constexpr Color transform2(Color color_a, Color color_b, BinaryOp transform_fn) {
		return Color(transform_fn(color_a.r, color_b.r), transform_fn(color_a.g, color_b.g),
		             transform_fn(color_a.b, color_b.b));
	}

	/// @brief The color scaled by @p intensity / 255, then divided by @p brightness_divider.
	/// @param intensity Scale, out of 255.
	/// @param brightness_divider Divisor applied after the scale.
	/// @return The new color.
	[[nodiscard]] constexpr Color adjust(uint8_t intensity, uint8_t brightness_divider) const {
		return transform([intensity, brightness_divider](channel_type channel) {
			return static_cast<channel_type>((channel * intensity / 255) / brightness_divider);
		});
	}

	/// @brief The color scaled by @p numerator / @p divisor, which must be less than 1.
	/// @param numerator The scale's numerator.
	/// @param divisor The scale's denominator.
	/// @return The new color.
	[[nodiscard]] constexpr Color adjust_fractional(uint16_t numerator, uint16_t divisor) const {
		return transform([numerator, divisor](channel_type channel) {
			return static_cast<channel_type>((channel * numerator) / divisor);
		});
	}

	/// @brief The color rotated by one radian about the grey axis: a complement of about the same brightness.
	/// @return The rotated color.
	[[nodiscard]] constexpr Color rotate() const { return xform(kRotation); }

private:
	/// The color maths' fixed-point 1.0.
	static constexpr int32_t kOneQ15 = 65536;
	static constexpr float kCos1 = 0.5403F;
	static constexpr float kSin1 = 0.8414F;
	static constexpr uint32_t kCosQ15 = static_cast<uint32_t>(kCos1 * kOneQ15);
	static constexpr uint32_t kSinQ15 = static_cast<uint32_t>(kSin1 * kOneQ15);
	using Matrix = std::array<std::array<uint32_t, 4>, 4>;
	static constexpr Matrix kRotation = {{
	    {kCosQ15, 0, kSinQ15, 0},
	    {kSinQ15, kCosQ15, 0, 0},
	    {0, kSinQ15, kCosQ15, 0},
	    {0, 0, 0, kOneQ15},
	}};

	[[nodiscard]] constexpr Color xform(const Matrix& mat) const {
		return {
		    .r = static_cast<channel_type>((r * mat[0][0] + g * mat[1][0] + b * mat[2][0] + mat[3][0]) >> 16),
		    .g = static_cast<channel_type>((r * mat[0][1] + g * mat[1][1] + b * mat[2][1] + mat[3][1]) >> 16),
		    .b = static_cast<channel_type>((r * mat[0][2] + g * mat[1][2] + b * mat[2][2] + mat[3][2]) >> 16),
		};
	}

	/// @brief One channel of blend(): @p index of @p channel_a, the rest of @p channel_b. Inlined: a color takes
	/// three, and a call costs more than the body.
	/// @return The blended channel value.
	[[gnu::always_inline]] static constexpr channel_type blend_channel(uint32_t channel_a, uint32_t channel_b,
	                                                                   uint16_t index) {
		return blend_channel2(channel_a, channel_b, index, 65536 - index);
	}

	/// @brief One channel of blend2().
	///
	/// Weights are out of 65536, so a full weight does not fit a uint16_t: keep these parameters wide. Truncating
	/// them silently turns "keep all of this channel" into "keep none of it" and produces black.
	///
	/// Inlined, as blend_channel() is.
	///
	/// @return The blended channel value.
	[[gnu::always_inline]] static constexpr channel_type blend_channel2(uint32_t channel_a, uint32_t channel_b,
	                                                                    uint32_t index_a, uint32_t index_b) {
		const uint32_t blended = deluge::base::numeric::rshift_round(channel_a * index_a, 16)
		                         + deluge::base::numeric::rshift_round(channel_b * index_b, 16);
		return static_cast<channel_type>(std::clamp<uint32_t>(blended, 0, kChannelMax));
	}
};

static_assert(std::is_trivially_copyable_v<Color>, "Color must be trivially copyable");

} // namespace deluge::ui::gfx

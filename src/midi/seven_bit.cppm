/// @file
/// @brief 8-bit data carried in SysEx, whose data bytes have their top bit clear: the plain and run-length 7-bit
///        packings of the Sequential/DSI "packed data format" family, which host tools read.
///
/// Plain: each group of up to seven bytes is a byte of their high bits (bit j for byte j), then each byte's low 7
/// bits; the last group may be short.
///
/// Run-length: a stream of tokens. A first byte below 64 starts a dense token of 2 to 5 bytes: the size's offset (0,
/// 4, 12, 28) plus the bytes' high bits, then their low 7 bits. A first byte of 64 or more starts a run:
/// 64 + (length << 1) + the value's high bit; a length of 31 or more puts 31 there and the rest (up to 127) in a
/// second byte; then the value's low 7 bits. A lone byte is a run of one.

export module deluge.midi.seven_bit;
import std;

namespace deluge::midi::seven_bit {

constexpr std::size_t kGroup = 7;
constexpr std::uint8_t kLow = 0x7F;
constexpr std::uint8_t kRun = 64;
constexpr std::size_t kDenseMax = 5;
constexpr std::size_t kShortRunMax = 30;
constexpr std::size_t kLongRun = 31;
constexpr std::size_t kRunMax = kLongRun + 127;
/// A dense token's first-byte offset by its byte count; its high bits fill [offset, the next offset).
constexpr std::array<std::uint8_t, kDenseMax + 2> kDenseOffset{0, 0, 0, 4, 12, 28, 60};

/// @brief Bit j set where @p bytes[j]'s high bit is.
constexpr std::uint8_t high_bits(std::span<const std::uint8_t> bytes) {
	std::uint8_t high = 0;
	for (std::size_t j = 0; j < bytes.size(); ++j) {
		high = static_cast<std::uint8_t>(high | ((bytes[j] >> 7U) << j));
	}
	return high;
}

/// @brief @p low's 7 bits with bit @p j of @p high on top.
constexpr std::uint8_t with_high(std::uint8_t low, std::uint8_t high, std::size_t j) {
	return static_cast<std::uint8_t>((low & kLow) | (((high >> j) & 1U) << 7U));
}

/// @brief A cursor writing into a span, checking room before each token.
class Writer {
public:
	constexpr explicit Writer(std::span<std::uint8_t> out) : out_{out} {}
	[[nodiscard]] constexpr bool room(std::size_t n) const { return out_.size() - at_ >= n; }
	constexpr void put(std::uint8_t b) { out_[at_++] = b; }
	[[nodiscard]] constexpr std::size_t written() const { return at_; }

private:
	std::span<std::uint8_t> out_;
	std::size_t at_ = 0;
};

/// @brief One run token: @p length (1 to kRunMax) copies of @p value.
constexpr bool put_run(Writer& w, std::uint8_t value, std::size_t length) {
	const bool long_run = length > kShortRunMax;
	if (!w.room(long_run ? 3 : 2)) {
		return false;
	}
	const auto first = static_cast<std::uint8_t>(kRun + (value >> 7U));
	if (long_run) {
		w.put(static_cast<std::uint8_t>(first + (kLongRun << 1U)));
		w.put(static_cast<std::uint8_t>(length - kLongRun));
	}
	else {
		w.put(static_cast<std::uint8_t>(first + (length << 1U)));
	}
	w.put(value & kLow);
	return true;
}

/// @brief One dense token of 2 to 5 bytes.
constexpr bool put_dense(Writer& w, std::span<const std::uint8_t> bytes) {
	if (!w.room(bytes.size() + 1)) {
		return false;
	}
	w.put(static_cast<std::uint8_t>(kDenseOffset[bytes.size()] + high_bits(bytes)));
	for (const std::uint8_t b : bytes) {
		w.put(b & kLow);
	}
	return true;
}

} // namespace deluge::midi::seven_bit

export namespace deluge::midi::seven_bit {

/// @brief The bytes `pack` writes for @p bytes bytes: one more per group of seven begun.
[[nodiscard]] constexpr std::size_t packed_size(std::size_t bytes) {
	return bytes + ((bytes + kGroup - 1) / kGroup);
}

/// @brief Pack @p in plainly into @p out.
/// @return The bytes written; none when `packed_size(in.size())` exceeds @p out.
[[nodiscard]] constexpr std::optional<std::size_t> pack(std::span<std::uint8_t> out, std::span<const std::uint8_t> in) {
	if (packed_size(in.size()) > out.size()) {
		return std::nullopt;
	}
	std::size_t at = 0;
	for (auto rest = in; !rest.empty();) {
		const auto group = rest.first(std::min(rest.size(), kGroup));
		out[at++] = high_bits(group);
		for (const std::uint8_t b : group) {
			out[at++] = b & kLow;
		}
		rest = rest.subspan(group.size());
	}
	return at;
}

/// @brief Unpack plainly packed @p in into @p out, which may start where @p in starts: each output byte lies at or
///        before the input byte it is made from, and a group's high-bits byte is read before the group is written.
/// @return The bytes written; none when @p out is too small or @p in ends in a lone high-bits byte.
[[nodiscard]] constexpr std::optional<std::size_t> unpack(std::span<std::uint8_t> out,
                                                          std::span<const std::uint8_t> in) {
	const std::size_t tail = in.size() % (kGroup + 1);
	if (tail == 1) {
		return std::nullopt;
	}
	const std::size_t size = ((in.size() / (kGroup + 1)) * kGroup) + (tail == 0 ? 0 : tail - 1);
	if (size > out.size()) {
		return std::nullopt;
	}
	std::size_t at = 0;
	for (auto rest = in; !rest.empty();) {
		const auto group = rest.first(std::min(rest.size(), kGroup + 1));
		const std::uint8_t high = group[0];
		for (std::size_t j = 1; j < group.size(); ++j) {
			out[at++] = with_high(group[j], high, j - 1);
		}
		rest = rest.subspan(group.size());
	}
	return at;
}

/// @brief Pack @p in run-length into @p out.
/// @return The bytes written; none when they do not fit.
[[nodiscard]] constexpr std::optional<std::size_t> pack_rle(std::span<std::uint8_t> out,
                                                            std::span<const std::uint8_t> in) {
	Writer w{out};
	std::size_t pending = 0; // the first byte not yet written; those up to the current run are dense
	std::size_t at = 0;
	while (at < in.size()) {
		const std::size_t run_from = at;
		const std::uint8_t value = in[at++];
		while (at < in.size() && at - run_from < kRunMax && in[at] == value) {
			++at;
		}
		const bool is_run = at - run_from >= 2;
		// A lone byte joins the dense bytes, which wait for more until there are kDenseMax or the input ends.
		const std::size_t dense_to = is_run ? run_from : at;
		if (!is_run && dense_to - pending < kDenseMax && at < in.size()) {
			continue;
		}
		const auto dense = in.subspan(pending, dense_to - pending);
		if (dense.size() == 1 ? !put_run(w, dense[0], 1) : (!dense.empty() && !put_dense(w, dense))) {
			return std::nullopt;
		}
		if (is_run && !put_run(w, value, at - run_from)) {
			return std::nullopt;
		}
		pending = at;
	}
	return w.written();
}

/// @brief Unpack run-length packed @p in into @p out.
/// @return The bytes written; none when @p out is too small or @p in is not a whole sequence of tokens.
[[nodiscard]] constexpr std::optional<std::size_t> unpack_rle(std::span<std::uint8_t> out,
                                                              std::span<const std::uint8_t> in) {
	std::size_t written = 0;
	for (std::size_t at = 0; at < in.size();) {
		const std::uint8_t first = in[at++];
		if (first < kRun) {
			std::size_t size = 2;
			while (size <= kDenseMax && first >= kDenseOffset[size + 1]) {
				++size;
			}
			if (size > kDenseMax || in.size() - at < size || out.size() - written < size) {
				return std::nullopt;
			}
			const auto high = static_cast<std::uint8_t>(first - kDenseOffset[size]);
			for (std::size_t j = 0; j < size; ++j) {
				out[written++] = with_high(in[at++], high, j);
			}
			continue;
		}
		std::size_t length = static_cast<std::size_t>(first - kRun) >> 1U;
		const auto high = static_cast<std::uint8_t>((first - kRun) & 1U);
		if (length == kLongRun) {
			if (at == in.size()) {
				return std::nullopt;
			}
			length += in[at++];
		}
		if (at == in.size() || out.size() - written < length) {
			return std::nullopt;
		}
		std::ranges::fill(out.subspan(written, length), with_high(in[at++], high, 0));
		written += length;
	}
	return written;
}

} // namespace deluge::midi::seven_bit

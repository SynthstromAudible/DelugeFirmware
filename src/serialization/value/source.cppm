/// @file
/// @brief Where a streaming reader takes its text from, one chunk at a time.
export module deluge.serialization.value:source;

import std;

export namespace deluge::serialization {

/// @brief A document's text, handed out in chunks.
class Source {
public:
	Source() = default;
	Source(const Source&) = delete;
	Source& operator=(const Source&) = delete;
	Source(Source&&) = delete;
	Source& operator=(Source&&) = delete;
	virtual ~Source() = default;

	/// @brief The next chunk of the text, valid until the following call. Empty at the end of the text, or once the
	/// source has failed().
	[[nodiscard]] virtual std::string_view next() = 0;

	/// @brief Whether the source stopped because it could not read on, rather than at the end of the text.
	[[nodiscard]] constexpr virtual bool failed() const { return false; }
};

/// @brief A text already in memory, handed out in chunks of a fixed size (the last one shorter).
class TextSource final : public Source {
public:
	/// @param text The text, which must outlive the source.
	/// @param chunk The size of each chunk; 0 is taken as 1. By default the whole text is one chunk.
	constexpr explicit TextSource(std::string_view text, std::size_t chunk = std::numeric_limits<std::size_t>::max())
	    : rest_{text}, chunk_{std::max<std::size_t>(chunk, 1)} {}

	[[nodiscard]] constexpr std::string_view next() override {
		const std::string_view chunk = rest_.substr(0, chunk_);
		rest_.remove_prefix(chunk.size());
		return chunk;
	}

private:
	std::string_view rest_;
	std::size_t chunk_;
};

} // namespace deluge::serialization

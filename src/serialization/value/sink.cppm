/// @file
/// @brief Where a streaming writer puts its text.
export module deluge.serialization.value:sink;

import std;

export namespace deluge::serialization {

/// @brief Takes a document's text as it is written.
class Sink {
public:
	Sink() = default;
	Sink(const Sink&) = delete;
	Sink& operator=(const Sink&) = delete;
	Sink(Sink&&) = delete;
	Sink& operator=(Sink&&) = delete;
	virtual ~Sink() = default;

	/// @brief Take the next @p bytes of the text.
	virtual void write(std::string_view bytes) = 0;

	/// @brief Whether a write could not be taken; what follows it is dropped.
	[[nodiscard]] constexpr virtual bool failed() const { return false; }
};

/// @brief A sink that keeps the text in memory.
class StringSink final : public Sink {
public:
	constexpr void write(std::string_view bytes) override { text_.append(bytes); }

	/// @brief The text written.
	[[nodiscard]] constexpr std::string take() && { return std::move(text_); }

private:
	std::string text_;
};

} // namespace deluge::serialization

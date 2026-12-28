#pragma once

/// @file
/// @brief A Reader that reads JSON text from a Source as it goes, holding the open containers, their keys and the
/// token in hand, never the document.

#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/source.h"
#include "serialization/value.h"

import std.compat;

namespace deluge::serialization::schema {

/// @brief A Reader over JSON text, read from a Source one chunk at a time.
///
/// Its tokens are a ValueReader's over the tree parse_json() builds of the same text: a number is an integer when its
/// text has no `.`, `e` or `E`, else a real; text is unescaped (`\\u` escapes to UTF-8, surrogate pairs joined). It
/// holds a key buffer per depth, so each key next_key() gives stays valid until its record is left, and one buffer for
/// the scalar in hand; a key or text longer than a chunk is assembled there.
class JsonReader final : public Reader {
public:
	/// @param source The text; it must outlive the reader. The reader reads the root value's start at once.
	explicit JsonReader(Source& source);

	[[nodiscard]] Token peek() const override;
	void enter_record() override;
	[[nodiscard]] std::optional<std::string_view> next_key() override;
	void enter_list() override;
	[[nodiscard]] bool next_item() override;
	[[nodiscard]] std::optional<int64_t> integer() override;
	[[nodiscard]] std::optional<double> real() override;
	[[nodiscard]] std::optional<bool> boolean() override;
	[[nodiscard]] std::optional<std::string> text() override;
	[[nodiscard]] Value value() override;

	/// @brief Where the text stopped being JSON, once it has (or where reading stopped, when the source failed).
	/// Once set, peek() is End, every scalar nothing, next_key() nothing and next_item() false.
	[[nodiscard]] std::optional<ParseError> error() const { return error_; }

	/// @brief Whether the document was read whole and is JSON: no error, the root value consumed, and nothing after it
	/// but whitespace. It reads to the end of the source to see; text after the root sets the error at its first byte.
	[[nodiscard]] bool done();

	/// @brief Read past whatever of the document is left unread, then say whether it was read whole and is JSON, as
	/// done() does: for a walk that stopped early, which still learns whether the text was JSON.
	[[nodiscard]] bool read_to_end();

	/// @brief The most the reader has held at once, in bytes: its frames, its key store and the heap its buffers own.
	/// The source's chunk is the source's, and a value() tree the caller's.
	[[nodiscard]] std::size_t peak_bytes() const { return peak_; }

private:
	/// A record or list entered.
	struct Frame {
		bool list{false};
		bool entered{false}; ///< whether an entry has been stepped to
		bool over{false};    ///< whether its close has been read, or it was never a container
	};

	/// A byte of the text, or kEnd past it. An int with a sentinel rather than an optional: the lexer calls it on every
	/// byte, and kEnd sorts below every byte the lexer tests for (read_string's control-character check takes it too).
	static constexpr int kEnd = -1;

	[[nodiscard]] int byte();
	void advance();
	void skip_whitespace();
	[[nodiscard]] bool expect(char wanted);
	void fail();
	/// Note what the reader holds now, for peak_bytes(): constant time, from the running count of the keys' heap.
	void note_held();
	/// The key buffer of depth @p depth (from 0), made the first time a record at that depth reads a key.
	[[nodiscard]] std::string& key_at(std::size_t depth);

	/// Read the start of the value at the reading position: a container's bracket, or a scalar whole.
	void position();
	void read_value_start();
	void open(bool list, Token wanted);
	/// Step to a container's next entry: past the unread value, then the separator or the close.
	[[nodiscard]] bool step(char close);
	/// Consume the value the reader is on, a container whole, keeping nothing.
	void skip();
	/// Consume the value the reader is on as a scalar of @p wanted, or skip it.
	[[nodiscard]] bool take(Token wanted);

	// These append to a buffer the reader keeps (a depth's key, or the token), reusing its capacity from one key or
	// value to the next, so they take it by reference rather than return a new string.
	[[nodiscard]] bool read_string(std::string& out);
	[[nodiscard]] bool read_escape(std::string& out);
	[[nodiscard]] std::optional<uint32_t> read_hex4();
	[[nodiscard]] bool read_keyword(std::string_view keyword);
	[[nodiscard]] bool read_digits();
	[[nodiscard]] bool read_number();

	Source& source_;
	std::string_view chunk_;
	std::size_t at_{0};
	bool source_over_{false};
	uint32_t line_{1};
	uint32_t column_{1};
	std::optional<ParseError> error_;
	std::size_t peak_{0};

	Token pending_{Token::End};
	std::string token_;
	std::vector<Frame> frames_;
	/// The key buffer of each depth, each on the heap so that growing the store moves no key a caller holds a view of;
	/// made on a depth's first key, so lists make none.
	std::vector<std::unique_ptr<std::string>> keys_;
	/// The heap the made key buffers hold: each string object, and its text where that is not inline.
	std::size_t keys_held_{0};
};

} // namespace deluge::serialization::schema

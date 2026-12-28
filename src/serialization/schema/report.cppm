/// @file
/// @brief What a decode did that the document did not say, and why a document could not be read.
export module deluge.serialization.schema:report;

import std.compat;

export namespace deluge::serialization {

/// @brief Where a text stops being JSON.
struct ParseError {
	uint32_t line{1}; ///< 1-based
	uint32_t column{
	    1}; ///< 1-based, in bytes: the first byte that cannot be read, or one past the end of a text cut short
	bool operator==(const ParseError&) const = default;
};

} // namespace deluge::serialization

export namespace deluge::serialization::schema {

/// @brief One thing a decode did that the document did not say, at a path such as `outputs/3/arp/numOctaves`.
struct LoadNote {
	enum class Kind : uint8_t {
		Clamped,               ///< a value outside its field's range, stored at the nearest end of it
		UnknownWord,           ///< a word outside its field's list; the field keeps its value
		UnknownKeyKept,        ///< a key the schema does not know, kept and written back
		UnknownKeyDropped,     ///< a key a closed record does not know, dropped
		PluginStateKept,       ///< a plugin node no registered plugin reads, kept and written back
		PluginVersionDiffers,  ///< a plugin node of another version than its plugin writes, kept and written back
		SchemaRevisionDiffers, ///< a document of another schema revision, read best-effort
		TooManyItems,          ///< an item past the end of a fixed-size list, dropped
		UnknownKindDropped,    ///< an item or optional value naming a kind no alternative has, dropped
		ValueDropped,          ///< a number past what a document holds exactly (2^52), dropped with what holds it
	};
	Kind kind;
	std::string path;
	bool operator==(const LoadNote&) const = default;
};

/// @brief Everything a decode did that its document did not say.
struct LoadReport {
	std::vector<LoadNote> notes;
	/// @brief Whether the document said everything the decode did.
	/// @return True when there are no notes.
	[[nodiscard]] constexpr bool empty() const { return notes.empty(); }
	bool operator==(const LoadReport&) const = default;
};

/// @brief Why a document could not be read, and where.
struct LoadError {
	enum class Kind : uint8_t {
		NotADocument,    ///< the root is not a document with this format's header
		WrongKind,       ///< the header names another kind of document
		WrongType,       ///< a value of the wrong type for its field
		NoKind,          ///< a record of one of several kinds whose first key is not `kind`
		UnknownKind,     ///< a `kind` no alternative has
		DuplicateId,     ///< two items of an id-keyed list with one id
		BadPluginState,  ///< a plugin node that is not one
		NoCallerContext, ///< a value whose codec reads through a caller context the walk does not carry
		Malformed,       ///< the text is not a JSON document; `at` says where it stops being one
	};
	Kind kind;
	std::string path;
	std::optional<ParseError> at = std::nullopt; ///< where the text stops being JSON, for Malformed alone
	bool operator==(const LoadError&) const = default;
};

/// @brief A decoded record and what its decode did that the document did not say.
/// @tparam T The record's type.
template <typename T>
struct Loaded {
	T value;
	LoadReport report;
};

} // namespace deluge::serialization::schema

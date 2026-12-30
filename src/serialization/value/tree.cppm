/// @file
/// @brief The document tree: a Value is a scalar, an ordered map or an array.
export module deluge.serialization.value:tree;

import std.compat;
import deluge.base.text.number_format;

export namespace deluge::serialization {

/// In-memory, format-agnostic parse tree shared by the XML and JSON deserializers.
///
/// A Value is one of:
///   - Scalar: null, a bool, a number or text. Every scalar parsed from XML is text.
///   - Map:    an insertion-ordered sequence of (key, Value) pairs. NEVER std::map --
///             later components replay entries in file order, so ordering is load-bearing.
///   - Array:  an ordered sequence of Value.
///
/// A scalar keeps its text (str()): a number the text it was written with, or the shortest text of the width it was
/// made at, so a writer emits it as it was read; the typed queries (as_integer(), as_real(), as_bool()) read it.
class Value {
public:
	enum class Type : uint8_t { Scalar, Map, Array };

	/// @brief Make a text scalar.
	/// @param text The text.
	/// @return The value.
	[[nodiscard]] static constexpr Value make_text(std::string text) { return Value{std::move(text), Category::Text}; }
	/// @brief Make a whole number.
	/// @param n The number.
	/// @return The value, whose text is @p n in decimal.
	[[nodiscard]] static constexpr Value make_integer(int64_t n) {
		return Value{deluge::base::text::int_text(n), Category::Number};
	}
	/// @brief Make a real number, written as the shortest text that reads back as the same double.
	/// @param n The number.
	/// @return The value; null when @p n is not finite.
	[[nodiscard]] static Value make_real(double n);
	/// @brief Make a real number, written as the shortest text that reads back as the same float.
	/// @param n The number.
	/// @return The value; null when @p n is not finite.
	[[nodiscard]] static Value make_real(float n);
	/// @brief Make `true` or `false`.
	/// @param b The truth value.
	/// @return The value.
	[[nodiscard]] static constexpr Value make_bool(bool b) { return Value{b ? "true" : "false", Category::Bool}; }
	/// @brief Make `null`.
	/// @return The value.
	[[nodiscard]] static constexpr Value make_null() { return Value{"null", Category::Null}; }
	/// @brief Make a number from its text as written, which it keeps.
	/// Transitional: the legacy readers read every value as text; removed by A2.
	/// @param text A number's text, as JSON writes one.
	/// @return The value.
	[[nodiscard]] static constexpr Value make_number_text(std::string text) {
		return Value{std::move(text), Category::Number};
	}
	[[nodiscard]] static constexpr Value make_map() { return Value{std::vector<std::pair<std::string, Value>>{}}; }
	[[nodiscard]] static constexpr Value make_array() { return Value{std::vector<Value>{}}; }

	[[nodiscard]] constexpr Type type() const { return static_cast<Type>(data_.index()); }
	[[nodiscard]] constexpr bool is_scalar() const { return type() == Type::Scalar; }
	[[nodiscard]] constexpr bool is_map() const { return type() == Type::Map; }
	[[nodiscard]] constexpr bool is_array() const { return type() == Type::Array; }

	[[nodiscard]] constexpr bool is_null() const { return is_scalar() && category_ == Category::Null; }
	[[nodiscard]] constexpr bool is_bool() const { return is_scalar() && category_ == Category::Bool; }
	[[nodiscard]] constexpr bool is_number() const { return is_scalar() && category_ == Category::Number; }
	[[nodiscard]] constexpr bool is_text() const { return is_scalar() && category_ == Category::Text; }
	/// @brief Whether this is a whole number: a number whose text has no fraction or exponent and fits in int64_t.
	[[nodiscard]] constexpr bool is_integer() const { return as_integer().has_value(); }

	/// @brief A scalar's text: text as it is, a number as written, `true`, `false` or `null`.
	[[nodiscard]] constexpr const std::string& str() const { return std::get<std::string>(data_); }
	/// @brief A scalar's text, or `{map}` or `[array]`: for a message, where a value of any shape may turn up.
	[[nodiscard]] constexpr std::string_view scalar_text() const {
		if (const std::string* text = std::get_if<std::string>(&data_)) {
			return *text;
		}
		return is_map() ? "{map}" : "[array]";
	}
	/// @brief This whole number.
	/// @return It, or nullopt for anything that is not a whole number (see is_integer()).
	[[nodiscard]] std::optional<int64_t> as_integer() const;
	/// @brief This number, whole or not.
	/// @return It, or nullopt for anything that is not a number.
	[[nodiscard]] std::optional<double> as_real() const;
	/// @brief This truth value.
	/// @return It, or nullopt for anything that is not `true` or `false`.
	[[nodiscard]] std::optional<bool> as_bool() const;

	/// Equal when the structure, the order of entries, every key and scalar text, and whether each scalar is text, a
	/// number or a literal (`true`, `false`, `null`) match. Transitional, removed by A2: compares the text, not the
	/// value.
	constexpr friend bool operator==(const Value& a, const Value& b) {
		if (a.data_.index() != b.data_.index()) {
			return false;
		}
		if (a.is_scalar() && !a.same_category(b)) {
			return false;
		}
		return a.data_ == b.data_;
	}

	// Map accessor. Appends (key, value) at the end, preserving insertion order.
	// Duplicate keys are permitted (later components decide how to handle them);
	// find() returns the first match.
	constexpr void set(std::string key, Value value) {
		std::get<MapType>(data_).emplace_back(std::move(key), std::move(value));
	}
	/// @brief The first entry at @p key: a pointer into this tree, null when there is none (the non-owning "absent").
	/// @param key The entry's key.
	/// @return The entry's value, or nullptr.
	[[nodiscard]] constexpr const Value* find(std::string_view key) const {
		const auto& entries = std::get<MapType>(data_);
		for (const auto& entry : entries) {
			if (entry.first == key) {
				return &entry.second;
			}
		}
		return nullptr;
	}
	[[nodiscard]] constexpr const std::vector<std::pair<std::string, Value>>& entries() const {
		return std::get<MapType>(data_);
	}
	/// @brief The first entry at @p key, mutable, or nullptr (also for a value that is not a map): a pointer into this
	/// tree, null as the non-owning "absent".
	/// @param key The entry's key.
	/// @return The entry's value, or nullptr.
	[[nodiscard]] constexpr Value* find_mut(std::string_view key) {
		if (!is_map()) {
			return nullptr;
		}
		for (auto& entry : std::get<MapType>(data_)) {
			if (entry.first == key) {
				return &entry.second;
			}
		}
		return nullptr;
	}
	/// @brief Replace the first entry at @p key with @p value in its position, or append it when there is none.
	/// @param key   The entry's key.
	/// @param value The new value.
	constexpr void replace_or_append(std::string_view key, Value value) {
		if (Value* held = find_mut(key)) {
			*held = std::move(value);
			return;
		}
		set(std::string(key), std::move(value));
	}
	/// @brief Erase the first entry at @p key.
	/// @param key The entry's key.
	/// @return Whether there was one (never, for a value that is not a map).
	constexpr bool erase(std::string_view key) {
		if (!is_map()) {
			return false;
		}
		auto& entries = std::get<MapType>(data_);
		const auto found = std::ranges::find(entries, key, &std::pair<std::string, Value>::first);
		if (found == entries.end()) {
			return false;
		}
		entries.erase(found);
		return true;
	}

	// Array accessors.
	constexpr void append(Value value) { std::get<std::vector<Value>>(data_).push_back(std::move(value)); }
	[[nodiscard]] constexpr const std::vector<Value>& items() const { return std::get<std::vector<Value>>(data_); }

private:
	using MapType = std::vector<std::pair<std::string, Value>>;

	/// What a scalar is.
	enum class Category : uint8_t { Null, Bool, Number, Text };

	constexpr Value(std::string text, Category category) : data_(std::move(text)), category_(category) {}
	/// @brief Whether this and @p other are both text, both numbers, or both literals.
	[[nodiscard]] constexpr bool same_category(const Value& other) const {
		const auto literal = [](Category c) { return c == Category::Null || c == Category::Bool; };
		return category_ == other.category_ || (literal(category_) && literal(other.category_));
	}
	constexpr explicit Value(MapType m) : data_(std::move(m)) {}
	constexpr explicit Value(std::vector<Value> a) : data_(std::move(a)) {}

	std::variant<std::string, MapType, std::vector<Value>> data_;
	Category category_{Category::Text}; ///< meaningful only for a Scalar

	// type() casts data_.index() to Type, so the enum's order MUST match the variant's alternatives.
	// Enforce it at compile time — a reorder of either would otherwise silently misclassify every node.
	static_assert(std::variant_size_v<decltype(data_)> == 3);
	static_assert(static_cast<std::size_t>(Type::Scalar) == 0
	              && std::is_same_v<std::variant_alternative_t<0, decltype(data_)>, std::string>);
	static_assert(static_cast<std::size_t>(Type::Map) == 1
	              && std::is_same_v<std::variant_alternative_t<1, decltype(data_)>, MapType>);
	static_assert(static_cast<std::size_t>(Type::Array) == 2
	              && std::is_same_v<std::variant_alternative_t<2, decltype(data_)>, std::vector<Value>>);
};

} // namespace deluge::serialization

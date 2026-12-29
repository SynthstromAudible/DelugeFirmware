/// @file
/// @brief A Writer that writes JSON text to a Sink as it goes, holding nothing but the open containers.
export module deluge.serialization.json:writer;

import std.compat;
import deluge.serialization.schema;
import deluge.serialization.value;

export namespace deluge::serialization::schema {

/// @brief A Writer that writes JSON text to a Sink, laid out as write_json() lays out a tree: one entry per line,
/// tab-indented, `": "` after a key, `{}` and `[]` for an empty container, and a newline once the root value is
/// whole. Text is escaped as write_json() escapes it; a real is its shortest exact text at its own width (`null` when
/// not finite).
class JsonWriter final : public Writer {
public:
	/// @param sink Where the text goes; it must outlive the writer.
	explicit JsonWriter(Sink& sink);

	void begin_record() override;
	void key(std::string_view name) override;
	void end_record() override;
	void begin_list() override;
	void end_list() override;
	void integer(int64_t value) override;
	void boolean(bool value) override;
	void text(std::string_view value) override;
	void real(double value) override;
	void real(float value) override;
	void null() override;
	void value(const Value& subtree) override;

private:
	/// A record or list still open.
	struct Frame {
		bool list{false};
		bool empty{true};
	};

	void open(char bracket, bool list);
	void close(char bracket);
	/// Start a value: in a list, its separator and indent (a record's key did that already).
	void begin_value();
	/// End a value: the closing newline once it is the root.
	void end_value();
	/// The separator and indent before a container's next entry.
	void next_entry();
	/// A tab per open container.
	void indent();
	void bare(std::string_view text);
	void quoted(std::string_view text);
	template <typename Real>
	void real_of(Real value);

	Sink& sink_;
	std::vector<Frame> frames_;
};

} // namespace deluge::serialization::schema

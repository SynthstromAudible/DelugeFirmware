/// @file
/// @brief Host records and capture scopes: what a log call produced, kept for a spec to assert on.

export module deluge.base.log:capture;
import std;
import deluge.base.site;

export namespace deluge::log {

/// @brief One argument's value, as the renderer decodes it.
using Value = std::variant<std::uint64_t, std::int64_t, double, bool, std::string>;

/// @brief One log call's event on a host build.
class Record {
public:
	Record(const site::Record* site, std::span<const std::uint8_t> args, std::uint64_t time);

	[[nodiscard]] std::string_view channel() const;
	[[nodiscard]] site::Level level() const;
	/// @brief What the site emits: a log line, a contract violation, a span's begin or end, a counter or a stat.
	[[nodiscard]] site::Kind kind() const;
	[[nodiscard]] std::string_view format() const;
	[[nodiscard]] std::uint64_t time() const { return time_; }
	/// @brief The rendered line.
	[[nodiscard]] std::string text() const;
	/// @brief The rendered JSON object.
	[[nodiscard]] std::string json() const;
	/// @brief The argument named @p name (or numbered, for an unnamed placeholder).
	[[nodiscard]] std::optional<Value> field(std::string_view name) const;

private:
	const site::Record* site_;
	std::vector<std::uint8_t> args_;
	std::uint64_t time_;
};

/// @brief While alive, the calling thread's log records go here (the innermost capture wins), not to stderr.
class Capture {
public:
	Capture();
	~Capture();
	Capture(const Capture&) = delete;
	Capture& operator=(const Capture&) = delete;
	Capture(Capture&&) = delete;
	Capture& operator=(Capture&&) = delete;

	[[nodiscard]] std::span<const Record> records() const { return records_; }
	/// @brief Every record's text, one per line.
	[[nodiscard]] std::string text() const;
	/// @brief Keep @p record (the host sink calls this).
	void push(Record record) { records_.push_back(std::move(record)); }

private:
	std::vector<Record> records_;
	Capture* outer_;
};

/// @brief Apply `DELUGE_LOG`-style text (`name=level,*=level`, or a bare level for every channel) to the registered
///        channels, and keep it for channels registered later. Later rules win.
void set_level_from(std::string_view text);

/// @brief Write every frame from now on to @p path as the device's event stream, self-describing: a heartbeat at a
///        1 GHz clock, then each site's record inline before its first frame, so `deluge-events` decodes it with no
///        ELF. An empty path closes the file. `DELUGE_EVENTS_FILE` names one at startup.
void write_events_to(const std::filesystem::path& path);

/// @brief Errors logged outside any capture since the process started. The spec runner fails a run with any.
[[nodiscard]] std::size_t unexpected_errors();

} // namespace deluge::log

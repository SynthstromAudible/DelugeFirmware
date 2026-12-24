/// @file
/// @brief The host builds' event stream: decodes a frame body back to its record, keeps it in the innermost capture or
///        renders it to stderr, and applies DELUGE_LOG.

module;
#include "deluge_base_events.h"
#include "libdeluge/tier.h"
#include "libdeluge/trace.h"

module deluge.base.log;
import std;

namespace deluge::log {
namespace {

/// The calling thread's innermost capture, or null.
Capture*& innermost() {
	thread_local Capture* capture = nullptr;
	return capture;
}

std::atomic<std::size_t>& unexpected_error_count() {
	static std::atomic<std::size_t> count{0};
	return count;
}

/// The registered channels' levels, the DELUGE_LOG rules applied to them, and the stats.
struct Registry {
	std::mutex mutex;
	std::vector<std::pair<std::string_view, std::atomic<std::uint8_t>*>> channels;
	std::vector<std::pair<std::string, std::uint8_t>> rules; ///< "*" names every channel; later rules win.
	std::vector<::DelugeStat*> stats;
};

Registry& registry() {
	static Registry r;
	return r;
}

constexpr std::array<std::string_view, 6> kLevelNames{"trace", "debug", "info", "warn", "error", "off"};

std::optional<std::uint8_t> level_named(std::string_view name) {
	const auto found = std::ranges::find(kLevelNames, name);
	if (found == kLevelNames.end()) {
		return std::nullopt;
	}
	return static_cast<std::uint8_t>(found - kLevelNames.begin());
}

void apply_rules(const Registry& r, std::string_view channel, std::atomic<std::uint8_t>& level) {
	for (const auto& [name, value] : r.rules) {
		if (name == "*" || name == channel) {
			level.store(value, std::memory_order_relaxed);
		}
	}
}

/// Read DELUGE_LOG once, before the first channel registers.
void load_environment() {
	static const bool loaded = [] {
		if (const char* env = std::getenv("DELUGE_LOG"); env != nullptr) { // NOLINT(concurrency-mt-unsafe)
			set_level_from(env);
		}
		return true;
	}();
	static_cast<void>(loaded);
}

using Renderer = std::size_t (*)(const DelugeEventsSite*, const std::uint8_t*, std::size_t, char*, std::size_t);

std::string render(const site::Record* site, std::span<const std::uint8_t> args, Renderer renderer) {
	std::string out(256, '\0');
	std::size_t n = renderer(site, args.data(), args.size(), out.data(), out.size());
	if (n >= out.size()) {
		out.resize(n + 1);
		n = renderer(site, args.data(), args.size(), out.data(), out.size());
	}
	out.resize(n);
	return out;
}

/// The site id at the front of a frame body, and the bytes after it.
std::pair<std::uintptr_t, std::span<const std::uint8_t>> split_site(std::span<const std::uint8_t> body) {
	std::uintptr_t id = 0;
	std::size_t i = 0;
	for (unsigned shift = 0; i < body.size(); shift += 7) {
		const std::uint8_t byte = body[i++];
		id |= static_cast<std::uintptr_t>(byte & 0x7fU) << shift;
		if ((byte & 0x80U) == 0) {
			break;
		}
	}
	return {id, body.subspan(i)};
}

/// Whether stderr lines end with the logging call's address (DELUGE_LOG_LOCATIONS set), for llvm-symbolizer.
bool print_locations() {
	static const bool print = std::getenv("DELUGE_LOG_LOCATIONS") != nullptr; // NOLINT(concurrency-mt-unsafe)
	return print;
}

/// Keep @p record in the innermost capture, or print it (and count it when it is an error). Spans, counters and stats
/// are not printed: they are for captures and traces. @p caller is the logging call's address.
void deliver(Record record, const void* caller) {
	if (Capture* capture = innermost(); capture != nullptr) {
		capture->push(std::move(record));
		return;
	}
	if (record.kind() != site::Kind::Log && record.kind() != site::Kind::Contract) {
		return;
	}
	if (record.level() >= site::Level::Error) {
		unexpected_error_count().fetch_add(1, std::memory_order_relaxed);
	}
	const std::string_view level = kLevelNames.at(std::to_underlying(record.level()));
	if (print_locations()) {
		std::println(std::cerr, "[{} {}] {} @{}", level, record.channel(), record.text(), caller);
	}
	else {
		std::println(std::cerr, "[{} {}] {}", level, record.channel(), record.text());
	}
}

/// The event file DELUGE_EVENTS_FILE or write_events_to names: every frame, as the device writes its stream.
class EventFile {
public:
	/// Close the current file, if any, and open @p path (none when empty), starting it with a heartbeat.
	void open(const std::filesystem::path& path) {
		const std::scoped_lock lock{mutex_};
		close_locked();
		if (path.empty()) {
			return;
		}
		out_.open(path, std::ios::binary | std::ios::trunc);
		if (!out_) {
			std::println(std::cerr, "deluge: cannot write the event file {}", path.string());
			return;
		}
		last_ = deluge_trace_now();
		// The heartbeat: version 1, no build id, a 1 GHz clock (deluge_trace_now's nanoseconds), its time, no drops.
		std::vector<std::uint8_t> payload{1, 0};
		append(payload, std::uint32_t{1'000'000'000});
		append(payload, last_);
		append(payload, std::uint32_t{0});
		write_frame(DELUGE_EVENTS_SITE_HEARTBEAT, 0, payload);
	}

	/// Write the frame of site @p id with @p payload, its record before it the first time the file names it.
	void write(std::uintptr_t id, std::span<const std::uint8_t> payload) {
		const std::scoped_lock lock{mutex_};
		if (!out_.is_open()) {
			return;
		}
		if (written_.insert(id).second) {
			write_frame(DELUGE_EVENTS_SITE_RECORD, 0, record_payload(id));
		}
		const std::uint64_t now = deluge_trace_now();
		write_frame(id, now - last_, payload);
		last_ = now;
	}

	void close() {
		const std::scoped_lock lock{mutex_};
		close_locked();
	}

private:
	template <class T>
	static void append(std::vector<std::uint8_t>& out, T value) {
		const auto raw = std::bit_cast<std::array<std::uint8_t, sizeof(T)>>(value);
		out.insert(out.end(), raw.begin(), raw.end());
	}

	static void append_leb(std::vector<std::uint8_t>& out, std::uint64_t value) {
		do {
			auto byte = static_cast<std::uint8_t>(value & 0x7fU);
			value >>= 7;
			out.push_back(value != 0 ? byte | 0x80U : byte);
		} while (value != 0);
	}

	/// Site @p id's record, its format cut to keep the frame within the stream's 255-byte frames; its location, when it
	/// has one and it fits after the format.
	static std::vector<std::uint8_t> record_payload(std::uintptr_t id) {
		const auto* site = reinterpret_cast<const site::Record*>(id);
		std::vector<std::uint8_t> out;
		append_leb(out, id);
		out.push_back(site->kind);
		out.push_back(site->level);
		out.push_back(site->arg_count);
		out.insert(out.end(), site->arg_types, site->arg_types + site->arg_count);
		const std::size_t channel_len = std::min<std::size_t>(site->channel_len, 32);
		out.push_back(static_cast<std::uint8_t>(channel_len));
		out.insert(out.end(), site->channel, site->channel + channel_len);
		// The frame's length byte, its site (one byte) and Δt (one byte, 0) come before the payload.
		const std::size_t room = 255 - 2 - out.size() - 2;
		const std::size_t format_len = std::min<std::size_t>(site->format_len, room);
		append(out, static_cast<std::uint16_t>(format_len));
		out.insert(out.end(), site->format, site->format + format_len);
		if (site->file != nullptr && 2 + site->file_len + 4 <= room - format_len) {
			append(out, static_cast<std::uint16_t>(site->file_len));
			out.insert(out.end(), site->file, site->file + site->file_len);
			append(out, site->line);
		}
		return out;
	}

	void write_frame(std::uint64_t site, std::uint64_t delta, std::span<const std::uint8_t> payload) {
		std::vector<std::uint8_t> frame{0};
		append_leb(frame, site);
		append_leb(frame, delta);
		frame.insert(frame.end(), payload.begin(), payload.end());
		if (frame.size() - 1 > 255) {
			return;
		}
		frame[0] = static_cast<std::uint8_t>(frame.size() - 1);
		out_.write(reinterpret_cast<const char*>(frame.data()), static_cast<std::streamsize>(frame.size()));
	}

	void close_locked() {
		if (out_.is_open()) {
			out_.close();
		}
		written_.clear();
	}

	std::mutex mutex_;
	std::ofstream out_;
	std::uint64_t last_ = 0;
	std::unordered_set<std::uintptr_t> written_;
};

/// The process's event file: opened from DELUGE_EVENTS_FILE on first use, closed at exit. Never destroyed, so a frame
/// written during another static's destruction finds it closed rather than gone.
EventFile& event_file() {
	static EventFile* const file = [] {
		auto* f = new EventFile; // NOLINT(cppcoreguidelines-owning-memory): lives for the process, closed at exit.
		if (const char* path = std::getenv("DELUGE_EVENTS_FILE"); path != nullptr) { // NOLINT(concurrency-mt-unsafe)
			f->open(path);
		}
		std::atexit([] { event_file().close(); });
		return f;
	}();
	return *file;
}

/// The stat's body for its report: its site id, then count, min, max and sum.
site::Body<10 + 20> stat_body(const ::DelugeStat& stat) {
	site::Body<10 + 20> body;
	body.put_leb(stat.site);
	body.put(stat.count);
	body.put(stat.min);
	body.put(stat.max);
	body.put(stat.sum);
	return body;
}

/// Copy @p stat into @p out and reset it; false when it has never been added to. Each field is taken atomically, as
/// the render thread adds to it (an add between two fields' takes lands in this take or the next).
bool take(::DelugeStat& stat, ::DelugeStat& out) {
	constexpr auto kRelaxed = std::memory_order_relaxed;
	const std::uintptr_t site = std::atomic_ref{stat.site}.load(kRelaxed);
	if (site == 0) {
		return false;
	}
	out = ::DelugeStat{};
	out.site = site;
	out.level = stat.level;
	out.count = std::atomic_ref{stat.count}.exchange(0, kRelaxed);
	out.min = std::atomic_ref{stat.min}.exchange(std::numeric_limits<std::uint32_t>::max(), kRelaxed);
	out.max = std::atomic_ref{stat.max}.exchange(0, kRelaxed);
	out.sum = std::atomic_ref{stat.sum}.exchange(0, kRelaxed);
	return true;
}

} // namespace

void write_events_to(const std::filesystem::path& path) {
	event_file().open(path);
}

void register_stat(::DelugeStat& stat) {
	Registry& r = registry();
	const std::scoped_lock lock{r.mutex};
	r.stats.push_back(&stat);
}

void report_stats() {
	std::vector<::DelugeStat> taken;
	{
		Registry& r = registry();
		const std::scoped_lock lock{r.mutex};
		for (::DelugeStat* stat : r.stats) {
			const auto* level = static_cast<const std::atomic<std::uint8_t>*>(stat->level);
			::DelugeStat out{};
			// A stat with no samples since its last report has nothing to say.
			if (std::atomic_ref{stat->count}.load(std::memory_order_relaxed) != 0
			    && level->load(std::memory_order_relaxed) == DELUGE_EVENTS_TRACE && take(*stat, out)) {
				taken.push_back(out);
			}
		}
	}
	for (const ::DelugeStat& stat : taken) {
		const auto body = stat_body(stat).view();
		deluge_trace_emit(body.data(), body.size());
	}
}

void register_channel(std::string_view name, std::atomic<std::uint8_t>& level) {
	load_environment();
	Registry& r = registry();
	const std::scoped_lock lock{r.mutex};
	r.channels.emplace_back(name, &level);
	apply_rules(r, name, level);
}

void set_level_by_hash(std::uint32_t hash, std::uint8_t level) {
	Registry& r = registry();
	const std::scoped_lock lock{r.mutex};
	for (const auto& [name, channel_level] : r.channels) {
		if (site::channel_hash(name) == hash) {
			channel_level->store(std::min<std::uint8_t>(level, DELUGE_EVENTS_OFF), std::memory_order_relaxed);
		}
	}
}

void set_level_from(std::string_view text) {
	Registry& r = registry();
	const std::scoped_lock lock{r.mutex};
	for (const auto part : text | std::views::split(',')) {
		const std::string_view rule{part.begin(), part.end()};
		const std::size_t eq = rule.find('=');
		const std::string_view name = eq == std::string_view::npos ? "*" : rule.substr(0, eq);
		const std::string_view value = eq == std::string_view::npos ? rule : rule.substr(eq + 1);
		if (const auto level = level_named(value)) {
			r.rules.emplace_back(std::string{name}, *level);
		}
	}
	for (const auto& [name, level] : r.channels) {
		apply_rules(r, name, *level);
	}
}

std::size_t unexpected_errors() {
	return unexpected_error_count().load(std::memory_order_relaxed);
}

Record::Record(const site::Record* site, std::span<const std::uint8_t> args, std::uint64_t time)
    : site_{site}, args_{args.begin(), args.end()}, time_{time} {
}

std::string_view Record::channel() const {
	return {site_->channel, site_->channel_len};
}

site::Level Record::level() const {
	return static_cast<site::Level>(site_->level);
}

site::Kind Record::kind() const {
	return static_cast<site::Kind>(site_->kind);
}

std::string_view Record::format() const {
	return {site_->format, site_->format_len};
}

std::string Record::text() const {
	return render(site_, args_, deluge_events_render_text);
}

std::string Record::json() const {
	return render(site_, args_, deluge_events_render_json);
}

std::optional<Value> Record::field(std::string_view name) const {
	DelugeEventsValue v{};
	if (!deluge_events_field(site_, args_.data(), args_.size(), name.data(), name.size(), &v)) {
		return std::nullopt;
	}
	switch (v.type_code) {
	case DELUGE_EVENTS_U64:
		return Value{v.u};
	case DELUGE_EVENTS_I64:
		return Value{v.i};
	case DELUGE_EVENTS_F64:
		return Value{v.f};
	case DELUGE_EVENTS_BOOL:
		return Value{v.b};
	case DELUGE_EVENTS_STR:
		return Value{std::string{v.text, v.text_len}};
	default:
		return std::nullopt;
	}
}

Capture::Capture() : outer_{innermost()} {
	innermost() = this;
}

Capture::~Capture() {
	innermost() = outer_;
}

std::string Capture::text() const {
	std::string out;
	for (const Record& r : records_) {
		if (!out.empty()) {
			out += '\n';
		}
		out += r.text();
	}
	return out;
}

} // namespace deluge::log

extern "C" void deluge_trace_emit(const std::uint8_t* body, std::size_t length) noexcept {
	const auto [id, args] = deluge::log::split_site({body, length});
	try {
		deluge::log::event_file().write(id, args);
		deluge::log::deliver(
		    deluge::log::Record{reinterpret_cast<const deluge::site::Record*>(id), args, deluge_trace_now()},
		    __builtin_return_address(0));
	} catch (...) { // NOLINT(bugprone-empty-catch): a record that cannot be kept or printed is dropped, as the device
	                // drops a frame it has no room for.
	}
}

extern "C" void deluge_trace_emit_span(const std::uint8_t* body, std::size_t length, bool end) noexcept {
	const auto [id, args] = deluge::log::split_site({body, length});
	try {
		std::vector<std::uint8_t> with_context{args.begin(), args.end()};
		with_context.push_back(static_cast<std::uint8_t>(deluge_tier_current() | (end ? 0x80U : 0U)));
		deluge::log::event_file().write(id, with_context);
		deluge::log::deliver(
		    deluge::log::Record{reinterpret_cast<const deluge::site::Record*>(id), with_context, deluge_trace_now()},
		    __builtin_return_address(0));
	} catch (...) { // NOLINT(bugprone-empty-catch): as deluge_trace_emit, a record that cannot be kept is dropped.
	}
}

/// The caller's tier where no platform marks one (the spec trees): interaction. The host app's platform defines it.
extern "C" [[gnu::weak]] DelugeTier deluge_tier_current() noexcept {
	return DELUGE_TIER_INTERACTION;
}

/// A host stat is added to by one thread; a take on another is not synchronized with that add.
extern "C" bool deluge_stat_take(DelugeStat* stat, DelugeStat* out) noexcept {
	if (stat == nullptr || out == nullptr) {
		return false;
	}
	return deluge::log::take(*stat, *out);
}

extern "C" void deluge_stats_report_now() noexcept {
	try {
		deluge::log::report_stats();
	} catch (...) { // NOLINT(bugprone-empty-catch): a report that cannot be made is dropped, as a frame is.
	}
}

/// The host has no heartbeat: its stats are reported when asked, so there is nothing to turn off.
extern "C" void deluge_stats_set_reporting(bool /*on*/) noexcept {
}

extern "C" void deluge_log_register_channel(const char* name, std::size_t length, void* level) noexcept {
	deluge::log::register_channel({name, length}, *static_cast<std::atomic<std::uint8_t>*>(level));
}

extern "C" void deluge_stat_register(DelugeStat* stat) noexcept {
	deluge::log::register_stat(*stat);
}

extern "C" void deluge_trace_set_level(std::uint32_t hash, std::uint8_t level) noexcept {
	deluge::log::set_level_by_hash(hash, level);
}

extern "C" std::size_t deluge_trace_drain(std::uint8_t* /*out*/, std::size_t /*capacity*/) noexcept {
	return 0;
}

extern "C" std::uint64_t deluge_trace_now() noexcept {
	const auto since_epoch = std::chrono::steady_clock::now().time_since_epoch();
	return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(since_epoch).count());
}

/// The spec runner's view of deluge::log::unexpected_errors (`tests/support/spec_main.cpp` declares it weak).
extern "C" std::size_t deluge_log_unexpected_errors() noexcept {
	return deluge::log::unexpected_errors();
}

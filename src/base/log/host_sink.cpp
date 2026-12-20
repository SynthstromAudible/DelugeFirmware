/// @file
/// @brief The host builds' event stream: decodes a frame body back to its record, keeps it in the innermost capture or
///        renders it to stderr, and applies DELUGE_LOG.

module;
#include "deluge_base_events.h"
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

/// The registered channels' levels, and the DELUGE_LOG rules applied to them.
struct Registry {
	std::mutex mutex;
	std::vector<std::pair<std::string_view, std::atomic<std::uint8_t>*>> channels;
	std::vector<std::pair<std::string, std::uint8_t>> rules; ///< "*" names every channel; later rules win.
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

/// Keep @p record in the innermost capture, or print it (and count it when it is an error). @p caller is the logging
/// call's address.
void deliver(Record record, const void* caller) {
	if (Capture* capture = innermost(); capture != nullptr) {
		capture->push(std::move(record));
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

} // namespace

void register_channel(std::string_view name, std::atomic<std::uint8_t>& level) {
	load_environment();
	Registry& r = registry();
	const std::scoped_lock lock{r.mutex};
	r.channels.emplace_back(name, &level);
	apply_rules(r, name, level);
}

void set_level_by_hash(std::uint32_t hash, std::uint8_t level) {
	const auto fnv1a = [](std::string_view name) {
		std::uint32_t h = 0x811c9dc5U;
		for (const char c : name) {
			h = (h ^ static_cast<std::uint8_t>(c)) * 0x01000193U;
		}
		return h;
	};
	Registry& r = registry();
	const std::scoped_lock lock{r.mutex};
	for (const auto& [name, channel_level] : r.channels) {
		if (fnv1a(name) == hash) {
			channel_level->store(std::min<std::uint8_t>(level, 5), std::memory_order_relaxed);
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
		deluge::log::deliver(
		    deluge::log::Record{reinterpret_cast<const deluge::site::Record*>(id), args, deluge_trace_now()},
		    __builtin_return_address(0));
	} catch (...) { // NOLINT(bugprone-empty-catch): a record that cannot be kept or printed is dropped, as the device
	                // drops a frame it has no room for.
	}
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

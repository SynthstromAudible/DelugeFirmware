#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"

import std.compat;

namespace deluge::base::notify {

namespace {
NoticeQueue g_notices;

/// @brief Does @p n write the popup slot: a popup, an error popup, a notification or a cancel of the slot?
bool takes_slot(const Notice& n) {
	switch (n.kind) {
	case Notice::Kind::Error:
	case Notice::Kind::Text:
	case Notice::Kind::Notification:
	case Notice::Kind::CancelPopup:
		return true;
	default:
		return false;
	}
}
/// Incremented by the notice_* helpers below when push() reports an overwrite. Relaxed
/// throughout: nothing is ordered against it, and it may be bumped from [any] context.
std::atomic<uint32_t> g_dropped{0};

/// The one place the helpers' `[[nodiscard]] bool` is consumed: a drop is counted, never ignored.
void push_counting_drops(const Notice& n) {
	if (!g_notices.push(n)) {
		g_dropped.fetch_add(1, std::memory_order_relaxed);
	}
}
} // namespace

PopupToken notice_popup(uint16_t string_id, uint8_t popup_type, bool persistent) {
	Notice n{};
	n.kind = Notice::Kind::Text;
	n.string_id = string_id;
	n.popup_type = popup_type;
	n.persistent = persistent;
	n.token = g_notices.next_token();
	push_counting_drops(n);
	return n.token;
}

PopupToken notice_popup_as(PopupToken token, std::string_view text, uint8_t popup_type, bool persistent) {
	Notice n{};
	n.kind = Notice::Kind::Text;
	n.popup_type = popup_type;
	n.persistent = persistent;
	n.token = token;
	const size_t len = text.size() < sizeof(n.text) - 1 ? text.size() : sizeof(n.text) - 1;
	std::memcpy(n.text, text.data(), len);
	n.text[len] = 0;
	push_counting_drops(n);
	return n.token;
}

PopupToken notice_popup(std::string_view text, uint8_t popup_type, bool persistent) {
	return notice_popup_as(g_notices.next_token(), text, popup_type, persistent);
}

bool popup_up(PopupToken token) {
	return g_notices.popup_up(token);
}

void popup_gone(PopupToken token) {
	g_notices.popup_gone(token);
}

void popup_slot_taken() {
	g_notices.popup_slot_taken();
}

PopupToken NoticeQueue::next_token() {
	PopupToken token = last_token_.fetch_add(1, std::memory_order_relaxed) + 1;
	if (token == 0) { // wrapped: 0 names none
		token = last_token_.fetch_add(1, std::memory_order_relaxed) + 1;
	}
	return token;
}

bool NoticeQueue::popup_up(PopupToken token) const {
	return token != 0 && slot_owner_.load(std::memory_order_relaxed) == token;
}

void NoticeQueue::popup_gone(PopupToken token) {
	PopupToken expected = token;
	(void)slot_owner_.compare_exchange_strong(expected, 0, std::memory_order_relaxed);
}

void NoticeQueue::popup_slot_taken() {
	slot_owner_.store(0, std::memory_order_relaxed);
}

uint32_t dropped_notices() {
	return g_dropped.load(std::memory_order_relaxed);
}

NoticeQueue& notices() {
	return g_notices;
}

namespace {
NoticeObserver g_observer = nullptr;
} // namespace

void set_notice_observer(NoticeObserver observer) {
	g_observer = observer;
}

bool NoticeQueue::push(const Notice& n) {
	if (g_observer != nullptr) {
		g_observer(n, NoticeTurn::Pushed);
	}
	if (takes_slot(n)) {
		slot_owner_.store(n.token, std::memory_order_relaxed);
	}
	if (n.kind == Notice::Kind::Working) {
		working_up_.store(true, std::memory_order_relaxed);
		working_raises_.fetch_add(1, std::memory_order_relaxed);
	}
	else if (n.kind == Notice::Kind::ClearWorking) {
		working_up_.store(false, std::memory_order_relaxed);
	}
	uint32_t head = head_.load(std::memory_order_relaxed);
	uint32_t tail = tail_.load(std::memory_order_acquire);
	bool overwrote = false;
	if (head - tail >= kNoticeCapacity) { // full: drop the oldest
		tail_.store(tail + 1, std::memory_order_release);
		overwrote = true;
	}
	ring_[head % kNoticeCapacity] = n;
	head_.store(head + 1, std::memory_order_release);
	return !overwrote;
}

bool NoticeQueue::pop(Notice& out) {
	uint32_t tail = tail_.load(std::memory_order_relaxed);
	if (tail == head_.load(std::memory_order_acquire)) {
		return false;
	}
	out = ring_[tail % kNoticeCapacity];
	tail_.store(tail + 1, std::memory_order_release);
	if (g_observer != nullptr) {
		g_observer(out, NoticeTurn::Popped);
	}
	return true;
}

void notice_text(std::string_view s, Notice::Kind k, uint8_t popup_type) {
	Notice n{};
	n.kind = k;
	n.popup_type = popup_type;
	const size_t len = s.size() < sizeof(n.text) - 1 ? s.size() : sizeof(n.text) - 1;
	std::memcpy(n.text, s.data(), len);
	n.text[len] = 0;
	push_counting_drops(n);
}

void notice_string(uint16_t string_id, Notice::Kind k, uint8_t popup_type) {
	Notice n{};
	n.kind = k;
	n.string_id = string_id;
	n.popup_type = popup_type;
	push_counting_drops(n);
}

void notice_error_code(int16_t code) {
	Notice n{};
	n.kind = Notice::Kind::Error;
	n.severity = Notice::Severity::Error;
	n.error_code = code;
	push_counting_drops(n);
}

void notice_notification(std::string_view title, std::string_view value) {
	Notice n{};
	n.kind = Notice::Kind::Notification;
	// "<title>\0<value>\0" in `text`: two NULs, and the value keeps priority over the title (see the
	// declaration's doc for legacy's own truncation order).
	const size_t room = sizeof(n.text) - 2;
	const size_t value_len = value.size() < room ? value.size() : room;
	const size_t title_len = title.size() < room - value_len ? title.size() : room - value_len;
	if (title_len != 0) {
		std::memcpy(n.text, title.data(), title_len);
	}
	n.text[title_len] = 0;
	n.value_at = static_cast<uint8_t>(title_len + 1);
	if (value_len != 0) {
		std::memcpy(n.text + n.value_at, value.data(), value_len);
	}
	n.text[n.value_at + value_len] = 0;
	push_counting_drops(n);
}

void notice_kind(Notice::Kind k, uint8_t popup_type) {
	Notice n{};
	n.kind = k;
	n.popup_type = popup_type;
	push_counting_drops(n);
}

bool working_up() {
	return g_notices.working_up() || outcomes().working_up();
}

uint32_t working_raises() {
	return g_notices.working_raises();
}

} // namespace deluge::base::notify

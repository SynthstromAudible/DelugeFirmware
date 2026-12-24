#include "model/edits/take_facts.h"

import std.compat;

namespace deluge::edits {

namespace {

TakeHandler* g_handler = nullptr;

} // namespace

void set_take_handler(TakeHandler* handler) noexcept {
	g_handler = handler;
}

TakeHandler* take_handler() noexcept {
	return g_handler;
}

} // namespace deluge::edits

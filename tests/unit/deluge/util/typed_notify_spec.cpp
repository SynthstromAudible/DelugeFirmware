#include "base/notify/message.h"
#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "util/notify.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::base::notify;

// clang-format off
describe typed_notify("notify typed raisers", $ {
	it("round-trips Error and engine Message through the plain fields", _ {
		Notice out{};
		while (notices().pop(out)) {}                       // drain anything earlier specs left
		notice(Error::INSUFFICIENT_RAM);
		notice(Message::SdCardError, Notice::Kind::Console);
		expect(notices().pop(out)).to_be_true();
		expect(error_of(out)).to_equal(Error::INSUFFICIENT_RAM);
		expect(notices().pop(out)).to_be_true();
		expect(out.kind).to_equal(Notice::Kind::Console);
		expect(message_of(out.string_id)).to_equal(Message::SdCardError);
	});
});

DELUGE_SPEC(typed_notify_spec, typed_notify)

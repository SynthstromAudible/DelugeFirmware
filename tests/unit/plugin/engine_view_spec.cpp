#include "plugin/instrument.h"
#include "plugin/types/engine_view.h"

#include <cstddef>
#include <type_traits>

#include "support/matchers/value_matchers.h"
#include <cppspec.hpp>

using namespace deluge::plugin;

// The record crosses from the render to the UI through Observation<T>, which takes a trivially copyable T, and is
// copied whole each block: keep it small. Every claim here is also a static_assert, so compiling this file proves it.
static_assert(std::is_trivially_copyable_v<EngineView>);
static_assert(sizeof(EngineView) <= 1024);
static_assert(EngineView{}.kind == EngineKind::None);
static_assert(!EngineView{}.sounding);
static_assert(ProcessOut{}.engine_view == nullptr);

// clang-format off
describe engine_view("the engine-view record", ${
	it("is trivially copyable and at most 1 KiB", _ {
		expect(std::is_trivially_copyable_v<EngineView>).to_be_true();
		to_be_at_most(expect(sizeof(EngineView)), std::size_t{1024});
	});

	it("defaults to no engine, not sounding", _ {
		const EngineView v;
		expect(static_cast<int>(v.kind)).to_equal(static_cast<int>(EngineKind::None));
		expect(v.sounding).to_be_false();
		expect(static_cast<int>(v.param_count)).to_equal(0);
		const ProcessOut out{};
		expect(out.engine_view).to_be_null();
		expect(static_cast<int>(out.engine_view_layer)).to_equal(0);
	});
});

CPPSPEC_SPEC(engine_view)

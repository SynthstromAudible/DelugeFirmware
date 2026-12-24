# What deluge_specs_driver in tests/support/cmake/specs.cmake does: one program for a folder's specs, and one test for
# each of them.

# What every program is given, as deluge_specs_driver does.
_DEPS = [
    "spec_main",
    "test_paths",
    "contract",
    "numeric",
    "containers",
    "concurrency",
    "text",
    "dsp_core",
    "dsp_vector",
    "dsp_drivers",
    "dsp_fixed",
    "log",
    "etl",
    "third_party",
]

_MAIN = """// `<program> <spec> [CppSpec options]` runs the spec whose file is named <spec>.cpp.
#include <cstdio>
#include <cstring>

%s

namespace {

struct SpecEntry {
	const char* name;
	int (*run)(int, char**);
};

constexpr SpecEntry kSpecs[] = {
%s
};

} // namespace

int main(int argc, char** argv) {
	if (argc >= 2) {
		for (const SpecEntry& spec : kSpecs) {
			if (std::strcmp(argv[1], spec.name) == 0) {
				return spec.run(argc - 1, argv + 1);
			}
		}
		std::fprintf(stderr, "%%s: no spec named %%s\\n", argv[0], argv[1]);
	}
	std::fprintf(stderr, "the specs:\\n");
	for (const SpecEntry& spec : kSpecs) {
		std::fprintf(stderr, "  %%s\\n", spec.name);
	}
	return 1;
}
"""

_HOST = ["native", "mac"]
_ALL = _HOST + ["arm"]

# In seconds, as CTest's. An emulator takes minutes for some of them.
_TIMEOUT = 1500

def _stem(path):
    return path.split("/")[-1].removesuffix(".cpp")

def _main(ctx, name, sources):
    stems = [_stem(path) for path in sources]
    return ctx.write(name, _MAIN % (
        "\n".join(["int " + stem + "(int, char**);" for stem in stems]),
        "\n".join(['\t{"' + stem + '", &' + stem + "}," for stem in stems]),
    ))

def _specs(ctx):
    host, arm = ctx.attrs.host_sources, ctx.attrs.arm_sources
    everywhere = [path for path in ctx.attrs.sources if path not in host + arm]
    for_host = {
        "sources": [_main(ctx, "host_main.cpp", everywhere + host)] + host,
        "deps": ctx.attrs.host_deps,
    }
    for_arm = {
        "sources": [_main(ctx, "arm_main.cpp", everywhere + arm)] + arm + ctx.attrs.arm_support,
        "defines": ctx.attrs.arm_defines,
    }
    ctx.executable(
        ctx.name,
        only = ctx.attrs.only or _ALL,
        sources = everywhere + ctx.attrs.support,
        when = {"native": for_host, "mac": for_host, "arm": for_arm},
        defines = ctx.attrs.defines,
        use = ctx.attrs.use,
        flags = ctx.attrs.flags + [
            "-Wno-missing-template-arg-list-after-template-kw",
            "-Wno-dollar-in-identifier-extension",
        ],
        include_dirs = (ctx.attrs.spec_dirs or [ctx.folder]) + ["tests"] + ctx.attrs.include_dirs,
        deps = _DEPS + ctx.attrs.deps,
        link_whole = ctx.attrs.link_whole,
    )
    for paths, only in [(everywhere, []), (host, _HOST), (arm, ["arm"])]:
        for stem in [_stem(path) for path in paths]:
            name = ctx.name + "." + stem if stem in ctx.attrs.shared_names else stem
            ctx.test(name, only = only, run = ctx.name, args = [stem, "--verbose"], timeout = _TIMEOUT)

specs = rule(
    implementation = _specs,
    attrs = {
        "sources": attr.sources(),
        # Other sources of the program.
        "support": attr.sources(default = []),
        "defines": attr.list(default = []),
        "flags": attr.list(default = []),
        "use": attr.list(default = []),
        # Where the specs find headers of their own, if not in the folder of the robin.toml.
        "spec_dirs": attr.folders(default = []),
        "include_dirs": attr.folders(default = []),
        "deps": attr.targets(default = []),
        "link_whole": attr.targets(default = []),
        # The platforms that have it, if not all do.
        "only": attr.list(default = []),
        # Specs, and what they need, for the host or the device's processor alone.
        "host_sources": attr.sources(default = []),
        "host_deps": attr.targets(default = []),
        "arm_sources": attr.sources(default = []),
        "arm_support": attr.sources(default = []),
        "arm_defines": attr.list(default = []),
        # Specs of which another program has one with the same name. Their tests are called <program>.<spec>.
        "shared_names": attr.list(default = []),
    },
    # A spec that no program has would look like one that passed.
    must_be_claimed = ["tests/unit/**/*_spec.cpp"],
)

_ENTRIES = """#include "entries.h"

#include <cstring>
#include <iterator>

%s
namespace {
const DelugeSceneSpecEntry kEntries[] = {
%s
};
} // namespace

extern "C" const DelugeSceneSpecEntry* deluge_scenes_spec_find(const char* id) {
	for (const DelugeSceneSpecEntry& entry : kEntries) {
		if (std::strcmp(entry.id, id) == 0) {
			return &entry;
		}
	}
	return nullptr;
}

extern "C" size_t deluge_scenes_spec_count(void) {
	return std::size(kEntries);
}

extern "C" const char* deluge_scenes_spec_id(size_t i) {
	return i < std::size(kEntries) ? kEntries[i].id : nullptr;
}
"""

def _scene_specs(ctx):
    ids = [path.removeprefix(ctx.folder + "/").removesuffix(".cpp") for path in ctx.attrs.sources]
    entries = ctx.write("entries.cpp", _ENTRIES % (
        "\n".join(["int " + id.replace("/", "_") + "(int, char**);" for id in ids]),
        "\n".join(['    {"' + id + '", &' + id.replace("/", "_") + "}," for id in ids]),
    ))
    ctx.library(
        ctx.name,
        only = ["app", "app-asan", "app-cov", "app-tsan"],
        sources = ctx.attrs.sources + ctx.attrs.support + [entries],
        use = ctx.attrs.use,
        flags = [
            "-Wno-missing-template-arg-list-after-template-kw",
            "-Wno-dollar-in-identifier-extension",
        ],
        defines = ctx.attrs.defines,
        include_dirs = ctx.attrs.include_dirs,
        public = {"include_dirs": ctx.attrs.public_include_dirs},
        deps = ctx.attrs.deps,
        private_deps = ctx.attrs.private_deps,
    )

# What tests/integration/ui/scenes/CMakeLists.txt does: a library of specs, which the app finds by their names.
scene_specs = rule(
    implementation = _scene_specs,
    attrs = {
        "sources": attr.sources(),
        "support": attr.sources(default = []),
        "defines": attr.list(default = []),
        "use": attr.list(default = []),
        "include_dirs": attr.folders(default = []),
        "public_include_dirs": attr.folders(default = []),
        "deps": attr.targets(default = []),
        "private_deps": attr.targets(default = []),
    },
    must_be_claimed = ["tests/integration/ui/scenes/**/*_spec.cpp"],
)

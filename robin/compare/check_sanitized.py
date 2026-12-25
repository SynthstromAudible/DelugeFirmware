"""Builds the specs with Clang's sanitizers and runs them.

Usage: check_sanitized.py [--robin <program>] [--jobs <number>] [<build> ...]
"""

from xml.etree import ElementTree

import common
from common import need

# For each build, the tests for which a sanitizer finds something in the code. The README says what.
COMMON = {
    "clean_codec_spec",
    "clean_gate_spec",
    "clip_schema_spec",
    "document_params_spec",
    "document_spec",
    "dsp_diff_O0",
    "dsp_diff_O2",
    "output_schema_spec",
    "param_schema_spec",
}
MEMORY = {
    "base_profile_spec",
    "bench_runner_spec",
    "delay_arena_spec",
    "notices_spec",
    "retire_list_spec",
    "shell_host_ui_buttons_spec",
    "slicer_preview_spec",
    "song_preview_decode_spec",
}
BUILDS = {
    "specs-ubsan": COMMON,
    "specs-asan": COMMON | MEMORY,
    "stress": set(),
}


def main():
    parser = common.arguments(__doc__)
    parser.add_argument(
        "builds", nargs="*", help=f"of {', '.join(BUILDS)} (default: all)"
    )
    options = parser.parse_args()
    builds = options.builds or list(BUILDS)
    need(set(builds) <= set(BUILDS), f"the builds are {', '.join(BUILDS)}")
    # GCC's std::stable_sort gives back its memory in another way than it got it.
    robin = common.Robin(options, {"ASAN_OPTIONS": "alloc_dealloc_mismatch=0"})
    options.scratch.mkdir(parents=True, exist_ok=True)

    for build in builds:
        results = options.scratch.resolve() / f"{build}.xml"
        results.unlink(missing_ok=True)
        done = robin(
            "test", build, "-j", robin.jobs, "--junit", str(results), apart=False
        )
        need(results.exists(), f"robin test {build}:\n{done.stdout[-8000:]}")
        cases = list(ElementTree.parse(results).getroot().iter("testcase"))
        failed = {
            case.get("name") for case in cases if case.find("failure") is not None
        }
        wrong = failed ^ BUILDS[build]
        missing = common.missing_tests(
            robin, build, [case.get("name") for case in cases]
        )
        need(
            not missing,
            f"{build}: {len(cases)} tests ran, and these did not: {missing}",
        )
        need(
            not wrong,
            f"{build}: other tests fail than expected: {sorted(wrong)}\n{done.stdout[-8000:]}",
        )
        print(
            f"{build}: {len(cases) - len(failed)} tests pass"
            + (f", {len(failed)} known to fail" if failed else "")
        )
    if "specs-asan" in builds:
        # Nothing runs it: it goes on until it finds something.
        robin.build("specs-asan:memmove_fuzz")
        print("the fuzzer builds")
    print("all checks passed")


if __name__ == "__main__":
    main()

"""Tests of the post-link placement gate over synthetic disassembly and symbol listings.

Gate placement-selftest:
    the placement gate reads llvm-objdump's functions with their direct branches and constants in order, follows
    lld's long-branch thunks to their targets, walks direct calls from its roots, cuts a boot function at a call or an
    instruction, reports SDRAM code reached, reads a vtable's entries with or without the Thumb
    bit, keeps each vtable's words and range by its symbol (two classes of one name keep their own), reports and
    allows a vtable by its class's demangled name, roots the hot walk at every vtable entry for a
    `[hot] dispatch` method, in SRAM or SDRAM, but not in a bench image, and fails a dispatch method no vtable names,
    strips Rust disambiguators before matching, fails a root that matches nothing, covers a known finding only for
    its rule, reports a known entry that covers nothing as stale, sums each function's stack reservations against
    the frame limit and reports a function of the ARM libraries' namespaces whose linked symbol is Thumb
"""

import re
import unittest
from pathlib import Path

import check_placement as cp
import tomllib

OBJDUMP = """
deluge.elf:\tfile format elf32-littlearm

Disassembly of section .text:

20090000 <boot_root>:
20090000:      \tpush\t{r7, lr}
20090002:      \tbl\t0x20090010 <helper> @ imm = #0xc
20090006:      \tldr\tr0, [pc, #0x4]
20090008:      \tpop\t{r7, pc}
2009000a:      \tb\t0x20090008 <boot_root+0x8> @ imm = #-0x6
2009000c:      \t.word\t0x20100040

20090010 <helper>:
20090010:      \tmovw\tr1, #0x80
20090014:      \tmovt\tr1, #0x2010
20090018:      \tb.w\t0x20090030 <__Thumbv7ABSLongThunk_ui_fn> @ imm = #0x14

20090030 <__Thumbv7ABSLongThunk_ui_fn>:
20090030:      \tmovw\tr12, #0x100
20090034:      \tmovt\tr12, #0xc20
20090038:      \tbx\tr12

20090040 <hot_root>:
20090040:      \tbeq.w\t0x20090010 <helper> @ imm = #-0x34
20090044:      \tbx\tlr

Disassembly of section .sdram_init:

0c200100 <ui_fn>:
0c200100:      \tbx\tlr
"""


class ParseTests(unittest.TestCase):
    def setUp(self):
        self.fns = cp.parse_functions(OBJDUMP)

    def test_reads_every_function_with_its_address(self):
        self.assertEqual(self.fns["boot_root"].address, 0x20090000)
        self.assertEqual(self.fns["ui_fn"].address, 0x0C200100)

    def test_calls_are_direct_branches_to_other_functions_only(self):
        self.assertEqual(self.fns["boot_root"].calls, {"helper"})
        self.assertEqual(self.fns["hot_root"].calls, {"helper"})
        self.assertEqual(self.fns["helper"].calls, {"__Thumbv7ABSLongThunk_ui_fn"})

    def test_collects_literal_words_and_movw_movt_pairs(self):
        self.assertIn(0x20100040, self.fns["boot_root"].constants)
        self.assertIn(0x20100080, self.fns["helper"].constants)

    def test_a_literal_word_printed_with_its_raw_bytes_is_read(self):
        # llvm-objdump prints a literal pool's raw bytes even with --no-show-raw-insn
        text = "0c18cc04 <f>:\n c18cc04:      \tldr\tr0, [pc, #0x0]\n c18cc08: cc a3 26 20  \t.word\t0x2026a3cc\n"
        self.assertEqual(cp.parse_functions(text)["f"].constants, {0x2026A3CC})


class TrapFillTests(unittest.TestCase):
    def test_bytes_past_a_functions_size_are_not_its_instructions(self):
        text = """
2010949e <get>:
2010949e:      \tbl\t0x20119112 <ctor> @ imm = #0x0
201094a2:      \tbx\tlr
201094a4:      \tbmi\t0x20109476 <lambda> @ imm = #-0x58
"""
        self.assertEqual(cp.parse_functions(text)["get"].calls, {"ctor", "lambda"})
        self.assertEqual(cp.parse_functions(text, {"get": 6})["get"].calls, {"ctor"})


class ReachTests(unittest.TestCase):
    def test_a_thunk_leads_to_its_target(self):
        fns = cp.parse_functions(OBJDUMP)
        graph = cp.call_graph(fns)
        self.assertEqual(graph["__Thumbv7ABSLongThunk_ui_fn"], {"ui_fn"})
        parents = cp.reach(graph, ["boot_root"])
        self.assertEqual(
            cp.path(parents, "ui_fn"),
            ["boot_root", "helper", "__Thumbv7ABSLongThunk_ui_fn", "ui_fn"],
        )

    def test_a_violation_names_the_sdram_function_reached(self):
        fns = cp.parse_functions(OBJDUMP)
        parents = cp.reach(cp.call_graph(fns), ["hot_root"])
        found = cp.sdram_reached(fns, parents, 0x0C000000, 0x10000000)
        self.assertEqual([v.function for v in found], ["ui_fn"])

    def test_the_findings_come_from_the_walk_it_is_given(self):
        fns = cp.parse_functions(OBJDUMP)
        # A walk that reached only the thunk's target, from a root of its own
        parents = {"hot_root": None, "ui_fn": "hot_root"}
        found = cp.sdram_reached(fns, parents, 0x0C000000, 0x10000000, rule="pre_sdram")
        self.assertEqual(
            [(v.rule, v.function, v.chain) for v in found],
            [("pre_sdram", "ui_fn", ["hot_root", "ui_fn"])],
        )


class PrefixTests(unittest.TestCase):
    def test_only_calls_and_constants_before_the_until_call_count(self):
        text = """
20090100 <start>:
20090100:      \tbl\t0x20090010 <helper> @ imm = #0x0
20090104:      \tbl\t0x20090200 <init_sdram_memory> @ imm = #0x0
20090108:      \tbl\t0x20090040 <hot_root> @ imm = #0x0
2009010c:      \t.word\t0x20100040
"""
        fn = cp.parse_functions(text)["start"]
        names = {
            "helper": "helper",
            "init_sdram_memory": "init_sdram_memory",
            "hot_root": "hot_root",
        }
        calls, constants = cp.prefix(fn, names, until="init_sdram_memory")
        self.assertEqual(calls, {"helper"})
        self.assertEqual(constants, set())

    def test_an_instruction_can_mark_the_cut(self):
        text = """
20090100 <start>:
20090100:      \tbl\t0x20090010 <helper> @ imm = #0x0
20090104:      \tmcr\tp15, #0x0, r0, c7, c5, #0x6
20090108:      \tbl\t0x20090040 <hot_root> @ imm = #0x0
"""
        fn = cp.parse_functions(text)["start"]
        calls, _ = cp.prefix(fn, {}, until_insn=r"mcr\s+p15, #0x0, r\d+, c7, c5, #0x6")
        self.assertEqual(calls, {"helper"})

    def test_an_until_that_matches_no_call_is_an_error(self):
        fn = cp.parse_functions(OBJDUMP)["boot_root"]
        with self.assertRaises(cp.ConfigError):
            cp.prefix(fn, {"helper": "helper"}, until="^nothing$")

    def test_a_prefix_needs_exactly_one_cut(self):
        fn = cp.parse_functions(OBJDUMP)["boot_root"]
        with self.assertRaises(cp.ConfigError):
            cp.prefix(fn, {})


class FrameTests(unittest.TestCase):
    TEXT = """
20101090 <remount>:
20101090:      \tpush\t{r4, r5, r6, r7, lr}
20101094:      \tpush.w\t{r8, r9, r10, r11}
20101098:      \tsub.w\tsp, sp, #0xb000
2010109c:      \tsub\tsp, #0x14
201010a0:      \tbx\tlr

201010b0 <mount>:
201010b0:      \tsubw\tsp, sp, #0x9a8
201010b4:      \tbx\tlr

201010c0 <throw_fmt>:
201010c0:      \tsub.w\tsp, sp, r5
201010c4:      \tsub\tsp, sp, #8
201010c8:      \tbx\tlr
"""

    def setUp(self):
        self.fns = cp.parse_functions(self.TEXT)

    def test_sums_every_immediate_stack_reservation(self):
        self.assertEqual(cp.frame_bytes(self.fns["remount"]), 0xB000 + 0x14)
        self.assertEqual(cp.frame_bytes(self.fns["mount"]), 0x9A8)

    def test_a_dynamic_reservation_is_not_counted(self):
        self.assertEqual(cp.frame_bytes(self.fns["throw_fmt"]), 8)

    def test_a_frame_over_the_limit_is_a_finding(self):
        found = cp.oversized_frames(self.fns, 8192)
        self.assertEqual([(v.rule, v.function) for v in found], [("frame", "remount")])
        self.assertEqual(found[0].chain, ["reserves 45076 B of stack (limit 8192 B)"])


class VtableTests(unittest.TestCase):
    def test_reports_entries_in_sdram_text_with_or_without_the_thumb_bit(self):
        words = {"Foo": [0x20090001, 0x0C200101], "Bar": [0x20090041]}
        self.assertEqual(
            cp.vtable_hits(words, 0x0C200000, 0x0C300000), {"Foo": [0x0C200101]}
        )

    def test_an_entry_whose_function_is_excused_is_no_hit(self):
        names = {0x0C200100: "Foo::read(Reader&)", 0x0C200200: "Foo::render()"}
        entries = [re.compile(r"^Foo::read\(")]
        self.assertEqual(
            cp.unexcused_hits([0x0C200101, 0x0C200201], names, entries), [0x0C200201]
        )


ANON = "_ZTVN12_GLOBAL__N_13FooE"
ANON_TOO = "_ZTVN12_GLOBAL__N_13FooE.llvm.7"


def _blob(base: int, words: list[int]) -> tuple[int, bytes]:
    return base, b"".join(w.to_bytes(4, "little") for w in words)


VT_SYMS = {
    ANON: (0x20300000, 8),
    ANON_TOO: (0x20300010, 8),
    "_ZTV5Empty": (0x20300020, 0),
    "_ZTV5InDram": (0x0C400000, 8),
    "not_a_vtable": (0x20300000, 8),
}
VT_BLOBS = [_blob(0x20300000, [0x20090001, 0x20090041, 0, 0, 0x20090101, 0x20090141])]
VT_DEMANGLED = {
    ANON: "vtable for (anonymous namespace)::Foo",
    ANON_TOO: "vtable for (anonymous namespace)::Foo",
    "_ZTV3Bar": "vtable for Bar",
}
VT_SDRAM_WORDS = {ANON: [0x0C200101], ANON_TOO: [0x0C200201], "_ZTV3Bar": [0x0C200301]}


class VtableWordsTests(unittest.TestCase):
    """The words of each SRAM vtable, by its symbol: two classes of one name (an anonymous namespace's in two
    translation units) keep their own."""

    def test_each_vtable_symbol_keeps_its_own_words(self):
        words = cp.vtable_words(VT_BLOBS, VT_SYMS)
        self.assertEqual(
            words, {ANON: [0x20090001, 0x20090041], ANON_TOO: [0x20090101, 0x20090141]}
        )

    def test_a_vtable_of_size_zero_or_outside_sram_has_no_words(self):
        words = cp.vtable_words(VT_BLOBS, VT_SYMS)
        self.assertNotIn("_ZTV5Empty", words)
        self.assertNotIn("_ZTV5InDram", words)


RANGES_OBJDUMP = """
20090000 <Foo::a()>:
20090000:      \tbx\tlr

20090040 <Foo::b()>:
20090040:      \tbx\tlr

20090100 <Foo::c()>:
20090100:      \tbx\tlr
"""


class VtableRangesTests(unittest.TestCase):
    def test_each_vtable_symbol_gives_its_range_with_its_own_entries(self):
        fns = cp.parse_functions(RANGES_OBJDUMP)
        syms = {ANON: (0x20300000, 8), ANON_TOO: (0x20300010, 8)}
        # Thumb bit set on the first two; the last word names no function
        words = {ANON: [0x20090001, 0x20090041], ANON_TOO: [0x20090101, 0x20097000]}
        self.assertEqual(
            sorted(cp.vtable_ranges(syms, words, fns)),
            [
                (0x20300000, 0x20300008, {"Foo::a()", "Foo::b()"}),
                (0x20300010, 0x20300018, {"Foo::c()"}),
            ],
        )

    def test_a_vtable_naming_no_function_or_of_size_zero_has_no_range(self):
        fns = cp.parse_functions(RANGES_OBJDUMP)
        syms = {ANON: (0x20300000, 8), ANON_TOO: (0x20300010, 0)}
        words = {ANON: [0x20097000, 0], ANON_TOO: [0x20090001]}
        self.assertEqual(cp.vtable_ranges(syms, words, fns), [])


class VtableFindingTests(unittest.TestCase):
    """The vtable rule reads symbols but reports and allows by the class's demangled name."""

    def test_each_vtable_with_an_sdram_entry_is_a_finding_by_its_class(self):
        found = cp.vtable_findings(
            VT_SDRAM_WORDS, VT_DEMANGLED, 0x0C200000, 0x0C300000, [], [], {}
        )
        self.assertEqual(
            [v.function for v in found],
            ["(anonymous namespace)::Foo", "(anonymous namespace)::Foo", "Bar"],
        )

    def test_a_class_is_allowed_by_its_demangled_name(self):
        found = cp.vtable_findings(
            VT_SDRAM_WORDS,
            VT_DEMANGLED,
            0x0C200000,
            0x0C300000,
            [re.compile(r"^\(anonymous namespace\)::Foo$")],
            [],
            {},
        )
        self.assertEqual([v.function for v in found], ["Bar"])


VT_OBJDUMP = """
20090100 <render_tick>:
20090100:      \tldr\tr0, [pc, #0x4]
20090102:      \tbx\tlr
20090104:      \t.word\t0x20300008

20090200 <Edit::apply>:
20090200:      \tbl\t0x0c200200 <record_pairs> @ imm = #0x0

Disassembly of section .sdram_init:

0c200200 <record_pairs>:
0c200200:      \tbx\tlr
"""


class VirtualReachTests(unittest.TestCase):
    def test_a_vtable_hot_code_loads_makes_its_entries_hot(self):
        fns = cp.parse_functions(VT_OBJDUMP)
        graph = cp.call_graph(fns)
        edges = cp.vtable_edges(fns, [(0x20300000, 0x20300010, {"Edit::apply"})])
        for name, extra in edges.items():
            graph[name] |= extra
        found = cp.sdram_reached(
            fns, cp.reach(graph, ["render_tick"]), 0x0C000000, 0x10000000
        )
        self.assertEqual([v.function for v in found], ["record_pairs"])
        self.assertEqual(found[0].chain, ["render_tick", "Edit::apply", "record_pairs"])

    def test_a_constant_outside_every_vtable_adds_no_edge(self):
        fns = cp.parse_functions(VT_OBJDUMP)
        self.assertEqual(
            cp.vtable_edges(fns, [(0x20400000, 0x20400010, {"Edit::apply"})]), {}
        )


DISPATCH_OBJDUMP = """
20090000 <Session::doTickForward(long)>:
20090000:      \tbl\t0x0c200200 <menu_redraw> @ imm = #0x0

20090040 <Arrangement::doTickForward(long)>:
20090040:      \tbx\tlr

20090080 <Session::render()>:
20090080:      \tbx\tlr

Disassembly of section .sdram_init:

0c200200 <menu_redraw>:
0c200200:      \tbx\tlr

0c200240 <Recorder::doTickForward(long)>:
0c200240:      \tbx\tlr
"""

DISPATCH_SYMS = {
    "_ZTV7Session": (0x20300000, 8),
    "_ZTV11Arrangement": (0x20300010, 4),
    "_ZTV8Recorder": (0x0C400000, 4),
}
DISPATCH_WORDS = {
    "_ZTV7Session": [0x20090001, 0x20090081],
    "_ZTV11Arrangement": [0x20090041],
    "_ZTV8Recorder": [0x0C200241],
}


class DispatchRootTests(unittest.TestCase):
    """The render calls some virtuals on objects built elsewhere: every vtable entry for one of them is a hot root."""

    def roots(self, patterns):
        fns = cp.parse_functions(DISPATCH_OBJDUMP)
        ranges = cp.vtable_ranges(DISPATCH_SYMS, DISPATCH_WORDS, fns)
        return cp.dispatch_roots(ranges, patterns, {n: n for n in fns})

    def test_every_classs_entry_for_a_named_method_is_a_root(self):
        self.assertEqual(
            self.roots([r"::doTickForward\("]),
            [
                "Arrangement::doTickForward(long)",
                "Recorder::doTickForward(long)",
                "Session::doTickForward(long)",
            ],
        )

    def test_a_method_no_vtable_names_is_an_error(self):
        with self.assertRaises(cp.ConfigError):
            self.roots([r"::doTickForward\(", r"::considerLaunchEvent\("])

    def test_a_vtable_linked_in_sdram_has_its_words_read_for_the_roots(self):
        blobs = [_blob(0x0C400000, [0x0C200241])]
        self.assertEqual(
            cp.vtable_words(blobs, DISPATCH_SYMS, lo=0), {"_ZTV8Recorder": [0x0C200241]}
        )
        self.assertEqual(cp.vtable_words(blobs, DISPATCH_SYMS), {})

    def test_the_hot_walk_from_a_dispatch_root_reaches_what_it_calls(self):
        fns = cp.parse_functions(DISPATCH_OBJDUMP)
        roots = self.roots([r"^Session::doTickForward\("])
        found = cp.sdram_reached(
            fns, cp.reach(cp.call_graph(fns), roots), 0x0C000000, 0x10000000
        )
        self.assertEqual(
            [(v.function, v.chain) for v in found],
            [("menu_redraw", ["Session::doTickForward(long)", "menu_redraw"])],
        )

    def test_a_bench_image_takes_no_dispatch_roots(self):
        config = {"hot": {"roots": [], "dispatch": [r"::doTickForward\("]}}
        self.assertEqual(cp.dispatch_patterns(config, bench_image=True), [])
        self.assertEqual(
            cp.dispatch_patterns(config, bench_image=False), [r"::doTickForward\("]
        )


class RootTests(unittest.TestCase):
    def test_the_boot_prefix_is_cut_once_sdram_has_been_restarted(self):
        config = tomllib.loads(
            Path(cp.__file__).with_name("placement_roots.toml").read_text()
        )
        start = next(
            e
            for e in config["pre_sdram"]["prefix"]
            if "runtime::device::start" in e["function"]
        )
        self.assertEqual(
            start.get("until"),
            "^deluge_platform_device::peripherals::flash::seal_xip_window$",
        )
        self.assertNotIn("until_insn", start)

    def test_a_root_pattern_matching_nothing_is_an_error(self):
        with self.assertRaises(cp.ConfigError):
            cp.match_roots(["^nothing_here$"], {"boot_root": "boot_root"})

    def test_a_stale_known_entry_fails_only_a_product_image(self):
        self.assertEqual(cp.verdict(findings=0, stale=1, bench_image=False), 1)
        self.assertEqual(cp.verdict(findings=0, stale=1, bench_image=True), 0)
        self.assertEqual(cp.verdict(findings=1, stale=0, bench_image=True), 1)

    def test_a_bench_image_leaves_out_the_app_tiers_roots(self):
        config = {"hot": {"roots": ["^irq$"], "app_roots": ["render_task"]}}
        self.assertEqual(
            cp.hot_patterns(config, bench_image=False), ["^irq$", "render_task"]
        )
        self.assertEqual(cp.hot_patterns(config, bench_image=True), ["^irq$"])

    def test_rust_disambiguators_are_stripped_before_matching(self):
        names = {"_RNvMs_x": "deluge_bsp[1a2b3c4d]::Board::new"}
        self.assertEqual(
            cp.match_roots([r"^deluge_bsp::Board::new$"], names), ["_RNvMs_x"]
        )


class HotReportTests(unittest.TestCase):
    def test_groups_namespaced_code_by_library_and_the_rest_by_first_component(self):
        sizes = {"a": 100, "b": 40, "c": 7}
        names = {
            "a": "deluge::dsp::f(int)",
            "b": "deluge::dsp::g()",
            "c": "Sound::render()",
        }
        self.assertEqual(
            cp.hot_report(["a", "b", "c"], sizes, names),
            [("deluge::dsp", 140), ("Sound", 7)],
        )


class KnownTests(unittest.TestCase):
    def test_a_known_finding_is_covered_and_an_unused_entry_is_stale(self):
        findings = [
            cp.Violation("hot", "_Z1av", ["r", "_Z1av"]),
            cp.Violation("hot", "_Z1bv", ["r", "_Z1bv"]),
        ]
        known = [
            {"rule": "hot", "function": r"^a\(\)$", "reason": "x"},
            {"rule": "hot", "function": r"^gone\(\)$", "reason": "y"},
        ]
        remaining, covered, stale = cp.apply_known(
            findings, known, {"_Z1av": "a()", "_Z1bv": "b()"}
        )
        self.assertEqual([v.function for v in remaining], ["_Z1bv"])
        self.assertEqual([v.function for v in covered], ["_Z1av"])
        self.assertEqual([k["function"] for k in stale], [r"^gone\(\)$"])

    def test_a_known_entry_covers_only_its_rule(self):
        findings = [cp.Violation("vtable", "a()", ["x"])]
        remaining, _, stale = cp.apply_known(
            findings, [{"rule": "hot", "function": "a", "reason": "x"}], {}
        )
        self.assertEqual(len(remaining), 1)
        self.assertEqual(len(stale), 1)


READELF = """
Symbol table '.symtab' contains 7 entries:
   Num:    Value  Size Type    Bind   Vis       Ndx Name
     0: 00000000     0 NOTYPE  LOCAL  DEFAULT   UND 
     1: 20099540     0 NOTYPE  LOCAL  DEFAULT     8 $t
     2: 20233fb1    88 FUNC    WEAK   DEFAULT     8 _ZN6deluge11instruments7classic5audio7sourcesW6deluge6render_blockEv
     3: 2009e42c   120 FUNC    WEAK   DEFAULT     8 _ZN6deluge11instruments7classic5audio7sourcesW6deluge7advanceEv
     4: 20234049    36 FUNC    LOCAL  HIDDEN      8 _ZN4glue4drawEv
     5: 20100001     4 OBJECT  GLOBAL DEFAULT     8 thumb_looking_data
     6: 0c186cc1   284 FUNC    GLOBAL DEFAULT     9 _ZN6deluge11instruments7classic5audio4coldEv
"""


class IsaTests(unittest.TestCase):
    def test_reads_the_thumb_bit_of_function_symbols_only(self):
        self.assertEqual(
            cp.thumb_functions(READELF),
            {
                "_ZN6deluge11instruments7classic5audio7sourcesW6deluge6render_blockEv": 0x20233FB0,
                "_ZN4glue4drawEv": 0x20234048,
                "_ZN6deluge11instruments7classic5audio4coldEv": 0x0C186CC0,
            },
        )

    def test_a_thumb_function_of_an_arm_namespace_is_a_finding(self):
        thumb = cp.thumb_functions(READELF)
        names = {
            "_ZN6deluge11instruments7classic5audio7sourcesW6deluge6render_blockEv": "deluge::instruments::classic::audio::sources::VirtualAnalogSource@deluge.instruments.classic.audio.sources::render_block()",
            "_ZN4glue4drawEv": "glue::draw()",
            "_ZN6deluge11instruments7classic5audio4coldEv": "deluge::instruments::classic::audio::cold()",
        }
        found = cp.isa_findings(
            thumb, names, ["^deluge::instruments::classic::audio::"]
        )
        self.assertEqual(
            [(v.rule, v.function) for v in found],
            [
                ("isa", "_ZN6deluge11instruments7classic5audio4coldEv"),
                (
                    "isa",
                    "_ZN6deluge11instruments7classic5audio7sourcesW6deluge6render_blockEv",
                ),
            ],
        )
        self.assertIn("0x20233fb0", found[1].chain[0])

    def test_module_owners_are_stripped_before_matching(self):
        self.assertEqual(
            cp.strip_owners("deluge::a::B@deluge.a::f(deluge::a::C@deluge.a const&)"),
            "deluge::a::B::f(deluge::a::C const&)",
        )

    def test_a_qualified_name_drops_the_return_type_and_the_parameters(self):
        q = cp.qualified_name
        self.assertEqual(q("deluge::a::f(int) const"), "deluge::a::f")
        self.assertEqual(
            q("deluge::base::numeric::Fixed<int, 31> deluge::a::f<int>(int, char)"),
            "deluge::a::f<int>",
        )
        self.assertEqual(
            q(
                "decltype(auto) std::__2::__dispatcher<0u>::__dispatch[abi:x]<V<a::f(int)::{lambda(auto:1&)#1}>>(V&&)"
            ),
            "std::__2::__dispatcher<0u>::__dispatch[abi:x]<V<a::f(int)::{lambda(auto:1&)#1}>>",
        )
        self.assertEqual(
            q("auto bool deluge::a::g<std::pair<int, int>>()"),
            "deluge::a::g<std::pair<int, int>>",
        )
        self.assertEqual(q("(anonymous namespace)::h(int)"), "(anonymous namespace)::h")
        self.assertEqual(q("memcpy"), "memcpy")

    def test_the_arm_names_are_configured(self):
        config = tomllib.loads(
            Path(cp.__file__).with_name("placement_roots.toml").read_text()
        )
        rx = [re.compile(a) for a in config["isa"]["arm"]]
        hit = lambda name: any(r.search(cp.qualified_name(name)) for r in rx)
        arm = [
            "deluge::instruments::classic::audio::sources::VirtualAnalogSource::render_block()",
            "void deluge::instruments::classic::audio::sources::VirtualAnalogKind::build<int>(int&)",
            "deluge::base::numeric::Fixed<int, 31> deluge::instruments::classic::audio::sources::f<int>(int)",
            "auto bool deluge::instruments::modern::audio::f()",
            "deluge::instruments::modern::matrix::Evaluator::run()",
            "deluge::synth::BasicSource<deluge::instruments::classic::audio::backend::Fixed>::render(int)",
            "deluge::synth::BasicEngine<deluge::instruments::classic::audio::backend::Fixed>::~BasicEngine()",
            "deluge::synth::Voice::render(int)",
            "deluge::instruments::classic::audio::sources::va::Shape<(deluge::instruments::classic::audio::sources::va::Wave)3>::render_block(int)",
            "deluge::instruments::classic::audio::matrix::ParamPlane<(deluge::instruments::classic::audio::matrix::Scope)0>::patch(int)",
            "deluge::instruments::classic::audio::engines::SlotEngine::render(int)",
            "deluge::instruments::classic::audio::engines::Dx7Engine::render(int)",
            "deluge::instruments::classic::audio::sources::SampleSource::render(int)",
            "deluge::instruments::classic::audio::sources::InputSource::render(int)",
            "deluge::instruments::classic::audio::modulation::synced_period_ticks(int const&)",
            "Envelope::render()",
            "deluge::instruments::classic::audio::modulation::Lfo::seat(int)",
            (
                "decltype(auto) std::__2::__variant_detail::__visitation::__base::__dispatcher<0u>::__dispatch[abi:nqe230100]"
                "<std::__2::__variant_detail::__visitation::__variant::__value_visitor<deluge::instruments::classic::audio::"
                "sources::VirtualAnalogSource::render_block(int)::$_0>&&>(int)"
            ),
            "void std::__2::__throw_if_valueless[abi:nqe230100]<std::__2::variant<deluge::instruments::classic::audio::sources::va::Shape<(deluge::instruments::classic::audio::sources::va::Wave)0>>&>(int)",
            "std::__2::array<deluge::instruments::classic::audio::voicing::UnisonPart, 8u>::~array()",
        ]
        thumb = [
            "deluge::instruments::classic::drawing::source_cycle()",
            "deluge::synth::HostBlock::clear()",
            "deluge::synth::NoteOnEvent::NoteOnEvent()",
            "SoundVoiceHost::voice_rendered(SoundVoice&, deluge::instruments::classic::audio::matrix::Block const&)",
            "std::__2::vector<int>::push_back(deluge::instruments::classic::audio::voicing::UnisonPart const&)",
            "deluge::modulation::CompiledRouting::make(deluge::instruments::classic::audio::matrix::RoutingBuild const&, unsigned char)",
            "deluge::synth::VoiceClock::tick()",
            "deluge::instruments::classic::audiofoo()",
            "EnvelopeEditor::draw()",
        ]
        self.assertEqual([n for n in arm if not hit(n)], [])
        self.assertEqual([n for n in thumb if hit(n)], [])


if __name__ == "__main__":
    unittest.main()

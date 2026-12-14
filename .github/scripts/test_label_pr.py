#! /usr/bin/env python3
"""Unit tests for label_pr.py and the PR template / labeler / labels consistency.

Run directly with:
    python3 .github/scripts/test_label_pr.py
"""

import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import yaml

sys.path.insert(0, str(Path(__file__).resolve().parent))

import label_pr as lp

GITHUB_DIR = Path(__file__).resolve().parents[1]
TEMPLATE = GITHUB_DIR / "PULL_REQUEST_TEMPLATE.md"


def body(
    summary="Fixes the thing", ticked=("Bug fix",), test="Play a clip", crlf=False
):
    boxes = "\n".join(
        f"- [{'x' if label in ticked else ' '}] {label}" for label in lp.TYPE_LABELS
    )
    text = (
        f"## Summary\n\n<!-- placeholder -->\n{summary}\n\n"
        f"## Type of change\n\n<!-- Tick one -->\n\n{boxes}\n\n"
        f"## What to test\n\n<!-- placeholder -->\n{test}\n\n"
        "## Checklist\n\n- [ ] I tested this on hardware\n"
    )
    return text.replace("\n", "\r\n") if crlf else text


class ParseSectionsTests(unittest.TestCase):
    def test_parses_sections_and_strips_comments(self):
        sections = lp.parse_sections(body())
        self.assertEqual(sections[lp.SUMMARY], "Fixes the thing")
        self.assertEqual(sections[lp.TEST_SECTION], "Play a clip")

    def test_placeholder_only_sections_are_empty(self):
        sections = lp.parse_sections(body(summary="", test=""))
        self.assertEqual(sections[lp.SUMMARY], "")
        self.assertEqual(sections[lp.TEST_SECTION], "")

    def test_multiline_comment_is_stripped(self):
        sections = lp.parse_sections("## Summary\n\n<!-- a\nb -->\ntext")
        self.assertEqual(sections[lp.SUMMARY], "text")

    def test_crlf(self):
        sections = lp.parse_sections(body(crlf=True))
        self.assertEqual(sections[lp.SUMMARY], "Fixes the thing")
        self.assertEqual(lp.checked_types(sections), ["type: fix"])

    def test_missing_and_empty_bodies(self):
        self.assertEqual(lp.parse_sections(None), {})
        self.assertEqual(lp.parse_sections(""), {})
        self.assertEqual(lp.parse_sections("just text"), {})


class UnclosedCommentTests(unittest.TestCase):
    def test_unclosed_comment_is_not_content(self):
        sections = lp.parse_sections("## Summary\n\n<!-- oops\n\n## What to test\nhi")
        self.assertEqual(sections["Summary"], "")


class CheckedTypesTests(unittest.TestCase):
    def test_one_box(self):
        self.assertEqual(
            lp.checked_types(
                lp.parse_sections(body(ticked=("Refactor (no behavior change)",)))
            ),
            ["type: refactor"],
        )

    def test_no_boxes(self):
        self.assertEqual(lp.checked_types(lp.parse_sections(body(ticked=()))), [])

    def test_several_boxes_in_template_order(self):
        sections = lp.parse_sections(
            body(ticked=("Chore (build, CI, docs, tooling)", "Bug fix"))
        )
        self.assertEqual(lp.checked_types(sections), ["type: fix", "type: chore"])

    def test_uppercase_x_and_unknown_boxes(self):
        sections = {lp.TYPE_SECTION: "- [X] Bug fix\n- [x] Something else"}
        self.assertEqual(lp.checked_types(sections), ["type: fix"])


class ProblemsTests(unittest.TestCase):
    def test_complete_description_has_no_problems(self):
        self.assertEqual(
            lp.problems(lp.parse_sections(body()), has_type_label=True), []
        )

    def test_missing_type(self):
        found = lp.problems(lp.parse_sections(body(ticked=())), has_type_label=False)
        self.assertEqual(len(found), 1)
        self.assertIn("Type of change", found[0])

    def test_several_types(self):
        found = lp.problems(
            lp.parse_sections(
                body(ticked=("Bug fix", "Chore (build, CI, docs, tooling)"))
            ),
            has_type_label=False,
        )
        self.assertEqual(len(found), 1)
        self.assertIn("more than one", found[0].lower())

    def test_existing_type_label_satisfies_the_type_requirement(self):
        self.assertEqual(
            lp.problems(lp.parse_sections(body(ticked=())), has_type_label=True), []
        )

    def test_empty_sections(self):
        found = lp.problems(
            lp.parse_sections(body(summary="", test="")), has_type_label=True
        )
        self.assertEqual(len(found), 2)

    def test_no_template_at_all_reports_everything(self):
        self.assertEqual(len(lp.problems({}, has_type_label=False)), 3)


class CommentBodyTests(unittest.TestCase):
    def test_marker_is_first_line(self):
        self.assertTrue(lp.comment_body(["x"]).startswith(lp.MARKER + "\n"))
        self.assertTrue(lp.comment_body([]).startswith(lp.MARKER + "\n"))

    def test_lists_each_problem(self):
        text = lp.comment_body(["first thing", "second thing"])
        self.assertIn("- first thing", text)
        self.assertIn("- second thing", text)

    def test_resolved_message(self):
        self.assertIn("complete", lp.comment_body([]))


class TemplateTests(unittest.TestCase):
    def test_template_has_every_section_and_type_box(self):
        text = TEMPLATE.read_text()
        sections = lp.parse_sections(text)
        for heading in (lp.SUMMARY, lp.TYPE_SECTION, lp.TEST_SECTION, "Checklist"):
            self.assertIn(heading, sections)
        for label in lp.TYPE_LABELS:
            self.assertIn(f"- [ ] {label}", text)

    def test_fresh_template_has_nothing_ticked_and_empty_sections(self):
        sections = lp.parse_sections(TEMPLATE.read_text())
        self.assertEqual(lp.checked_types(sections), [])
        self.assertEqual(sections[lp.SUMMARY], "")
        self.assertEqual(sections[lp.TEST_SECTION], "")


SHA = "a" * 40


def pr(body_text, draft=False, user_type="User", labels=(), number=9, sha=SHA):
    return {
        "number": number,
        "body": body_text,
        "draft": draft,
        "head": {"sha": sha},
        "user": {"login": "someone", "type": user_type},
        "labels": [{"name": name} for name in labels],
    }


class MainTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def run_main(
        self, *prs, existing_comment=None, current_labels=None, run_override=None
    ):
        """Runs main() against a fake gh. Returns (exit code, write calls, $GITHUB_OUTPUT)."""
        output = self.dir / "output"
        output.write_text("")
        calls = []
        self.lookups = []

        def run(args):
            if run_override:
                return run_override(args)
            if "repos/o/r/pulls" in args:
                self.lookups.append(args)
                return "".join(json.dumps(p) + "\n" for p in prs)
            if args[1].endswith("/labels") and "-X" not in args:
                labels = current_labels
                if labels is None:
                    number = int(args[1].split("/")[-2])
                    match = next(p for p in prs if p["number"] == number)
                    labels = [x["name"] for x in match["labels"]]
                return "".join(f"{name}\n" for name in labels)
            if "--paginate" in args:
                if existing_comment is None:
                    return ""
                return json.dumps({"id": 55, "body": existing_comment}) + "\n"
            calls.append(args)
            return ""

        code = lp.main(
            [],
            run=run,
            environ={
                "GITHUB_REPOSITORY": "o/r",
                "GITHUB_OUTPUT": str(output),
                "HEAD_OWNER": "fork",
                "HEAD_BRANCH": "fix/thing",
                "HEAD_SHA": SHA,
            },
            out=io.StringIO(),
        )
        return code, calls, output.read_text()

    def test_complete_pr_gets_type_label_and_no_comment(self):
        code, calls, _ = self.run_main(pr(body()))
        self.assertEqual(code, 0)
        self.assertEqual(
            calls,
            [
                [
                    "api",
                    "-X",
                    "POST",
                    "repos/o/r/issues/9/labels",
                    "-f",
                    "labels[]=type: fix",
                ]
            ],
        )

    def test_incomplete_pr_gets_one_comment(self):
        code, calls, _ = self.run_main(pr(body(ticked=(), summary="")))
        self.assertEqual(code, 0)
        self.assertEqual(len(calls), 1)
        self.assertEqual(
            calls[0][:4], ["api", "-X", "POST", "repos/o/r/issues/9/comments"]
        )
        self.assertIn("body=" + lp.MARKER, calls[0][-1])

    def test_existing_comment_is_edited_not_duplicated(self):
        _, calls, _ = self.run_main(
            pr(body(ticked=())), existing_comment=lp.comment_body(["old"])
        )
        self.assertEqual(len(calls), 1)
        self.assertEqual(
            calls[0][:4], ["api", "-X", "PATCH", "repos/o/r/issues/comments/55"]
        )

    def test_unchanged_comment_makes_no_write(self):
        found = lp.problems(lp.parse_sections(body(ticked=())), has_type_label=False)
        _, calls, _ = self.run_main(
            pr(body(ticked=())), existing_comment=lp.comment_body(found)
        )
        self.assertEqual(calls, [])

    def test_resolved_pr_edits_existing_comment_to_thanks(self):
        _, calls, _ = self.run_main(
            pr(body()), existing_comment=lp.comment_body(["old"])
        )
        patches = [c for c in calls if c[2] == "PATCH"]
        self.assertEqual(len(patches), 1)
        self.assertIn("complete", patches[0][-1])

    def test_resolved_pr_with_no_comment_stays_quiet(self):
        _, calls, _ = self.run_main(pr(body(), labels=["type: fix"]))
        self.assertEqual(calls, [])

    def test_several_boxes_add_no_label(self):
        _, calls, _ = self.run_main(
            pr(body(ticked=("Bug fix", "Chore (build, CI, docs, tooling)")))
        )
        self.assertFalse(
            any(
                "labels" in c[3] and c[2] == "POST" and c[3].endswith("/labels")
                for c in calls
            )
        )
        self.assertEqual(len(calls), 1)  # the comment

    def test_existing_type_label_is_never_duplicated_or_contradicted(self):
        _, calls, _ = self.run_main(
            pr(body(ticked=("Bug fix",)), labels=["type: deps"])
        )
        self.assertEqual(calls, [])

    def test_null_body_makes_one_comment_and_no_label(self):
        code, calls, _ = self.run_main(pr(None))
        self.assertEqual(code, 0)
        self.assertEqual(len(calls), 1)
        self.assertTrue(calls[0][3].endswith("/comments"))

    def test_drafts_and_bots_are_skipped(self):
        for draft_or_bot in (
            pr(body(), draft=True),
            pr(body(), user_type="Bot"),
            pr(None, user_type="Bot"),
        ):
            code, calls, output = self.run_main(draft_or_bot)
            self.assertEqual((code, calls), (0, []))
            self.assertEqual(
                output, "numbers<<EOF\n9\nEOF\n"
            )  # area labels still apply

    def test_label_added_since_the_event_is_respected(self):
        _, calls, _ = self.run_main(
            pr(body(ticked=("Bug fix",))), current_labels=["type: deps"]
        )
        self.assertEqual(calls, [])

    def test_only_the_bot_comment_is_ever_edited(self):
        seen = []

        def run_override(args):
            seen.append(args)
            return ""

        def run_with_pr(args):
            if "repos/o/r/pulls" in args:
                return json.dumps(pr(body())) + "\n"
            return run_override(args)

        self.run_main(run_override=run_with_pr)
        lookup = next(a for a in seen if "--paginate" in a)
        self.assertIn("github-actions[bot]", lookup[-1])

    def test_gh_failure_is_reported_but_never_fails_the_job(self):
        def run_override(args):
            raise subprocess.CalledProcessError(1, ["gh", *args], stderr="HTTP 403")

        code, _, _ = self.run_main(pr(body()), run_override=run_override)
        self.assertEqual(code, 0)

    def test_finds_the_pr_by_head_branch(self):
        _, _, output = self.run_main(pr(body()))
        self.assertEqual(len(self.lookups), 1)
        self.assertIn("head=fork:fix/thing", self.lookups[0])
        self.assertIn("state=open", self.lookups[0])
        self.assertEqual(output, "numbers<<EOF\n9\nEOF\n")

    def test_pr_whose_head_moved_on_is_left_to_the_newer_run(self):
        code, calls, output = self.run_main(pr(body(), sha="b" * 40))
        self.assertEqual((code, calls), (0, []))
        self.assertEqual(output, "numbers<<EOF\nEOF\n")

    def test_no_open_pr_does_nothing(self):
        code, calls, output = self.run_main()
        self.assertEqual((code, calls), (0, []))
        self.assertEqual(output, "numbers<<EOF\nEOF\n")

    def test_every_matching_pr_is_handled(self):
        _, calls, output = self.run_main(pr(body(), number=9), pr(body(), number=10))
        self.assertEqual(output, "numbers<<EOF\n9\n10\nEOF\n")
        self.assertEqual(
            [c[3] for c in calls],
            ["repos/o/r/issues/9/labels", "repos/o/r/issues/10/labels"],
        )

    def test_failed_lookup_is_reported_but_never_fails_the_job(self):
        def run_override(args):
            raise subprocess.CalledProcessError(1, ["gh", *args], stderr="HTTP 502")

        code, calls, output = self.run_main(run_override=run_override)
        self.assertEqual((code, calls, output), (0, [], ""))

    def test_comment_does_not_echo_the_pr_body(self):
        hostile = "## Summary\n\n@everyone $(rm -rf /) `x`\n\n## Type of change\n\n- [ ] Bug fix\n"
        _, calls, _ = self.run_main(pr(hostile))
        self.assertNotIn("@everyone", calls[-1][-1])
        self.assertNotIn("rm -rf", calls[-1][-1])


class ConfigConsistencyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.label_names = {
            e["name"] for e in yaml.safe_load((GITHUB_DIR / "labels.yml").read_text())
        }
        cls.labeler = yaml.safe_load((GITHUB_DIR / "labeler.yml").read_text())

    def test_type_checkbox_labels_exist(self):
        for label in lp.TYPE_LABELS.values():
            with self.subTest(label=label):
                self.assertIn(label, self.label_names)

    def test_labeler_only_applies_defined_area_labels(self):
        for label in self.labeler:
            with self.subTest(label=label):
                self.assertIn(label, self.label_names)
                self.assertTrue(label.startswith("area: "))

    def test_every_rule_is_a_nonempty_changed_files_glob_list(self):
        for label, rules in self.labeler.items():
            with self.subTest(label=label):
                self.assertEqual(len(rules), 1)
                globs = rules[0]["changed-files"][0]["any-glob-to-any-file"]
                self.assertTrue(globs)
                self.assertTrue(all(isinstance(glob, str) for glob in globs))

    def test_every_area_label_has_a_rule(self):
        areas = {name for name in self.label_names if name.startswith("area: ")}
        self.assertEqual(areas - set(self.labeler), set())


class WorkflowSafetyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = (GITHUB_DIR / "workflows" / "label-prs.yml").read_text()
        cls.workflow = yaml.safe_load(cls.text)
        cls.trigger = yaml.safe_load(
            (GITHUB_DIR / "workflows" / "pr-updated.yml").read_text()
        )

    def label_steps(self):
        return self.workflow["jobs"]["label"]["steps"]

    def test_no_workflow_uses_pull_request_target(self):
        for path in (GITHUB_DIR / "workflows").glob("*.yml"):
            with self.subTest(workflow=path.name):
                self.assertNotIn(
                    "pull_request_target", yaml.safe_load(path.read_text())[True]
                )

    def test_privileged_job_never_checks_out_pr_code(self):
        self.assertNotIn("pull_request.head", self.text)
        for job in self.workflow["jobs"].values():
            for step in job["steps"]:
                if step.get("uses", "").startswith("actions/checkout"):
                    self.assertNotIn("ref", step.get("with", {}))

    def test_privileged_job_reads_no_artifacts(self):
        self.assertNotIn("download-artifact", self.text)
        self.assertNotIn("actions", self.workflow["jobs"]["label"]["permissions"])

    def test_privileged_trigger_and_least_permissions(self):
        # PyYAML parses `on:` as True.
        self.assertEqual(
            self.workflow[True]["workflow_run"],
            {"workflows": [self.trigger["name"]], "types": ["completed"]},
        )
        self.assertEqual(
            self.workflow["jobs"]["label"]["permissions"],
            {"contents": "read", "pull-requests": "write"},
        )

    def test_trigger_workflow_has_no_permissions_and_no_checkout(self):
        self.assertEqual(self.trigger["permissions"], {})
        self.assertEqual(
            self.trigger[True]["pull_request"]["types"],
            ["opened", "reopened", "ready_for_review", "edited", "synchronize"],
        )
        for job in self.trigger["jobs"].values():
            self.assertNotIn("permissions", job)
            for step in job["steps"]:
                self.assertNotIn("uses", step)

    def test_privileged_checkout_does_not_persist_credentials(self):
        checkout = next(
            s
            for s in self.label_steps()
            if s.get("uses", "").startswith("actions/checkout")
        )
        self.assertIs(checkout["with"]["persist-credentials"], False)

    def test_labeler_is_add_only_and_gets_the_found_prs(self):
        labeler = next(
            s
            for s in self.label_steps()
            if s.get("uses", "").startswith("actions/labeler")
        )
        self.assertFalse(labeler["with"]["sync-labels"])
        self.assertEqual(
            labeler["with"]["pr-number"], "${{ steps.pr.outputs.numbers }}"
        )

    def test_head_reaches_the_script_only_through_env(self):
        script = next(s for s in self.label_steps() if s.get("id") == "pr")
        self.assertEqual(script["run"], "python .github/scripts/label_pr.py")
        self.assertEqual(
            set(script["env"]), {"GH_TOKEN", "HEAD_OWNER", "HEAD_BRANCH", "HEAD_SHA"}
        )

    def test_jobs_run_on_the_right_events(self):
        self.assertEqual(
            self.workflow["jobs"]["test"]["if"], "github.event_name == 'pull_request'"
        )
        self.assertEqual(
            self.workflow["jobs"]["label"]["if"],
            "github.event_name == 'workflow_run' && github.event.workflow_run.event == 'pull_request'",
        )


if __name__ == "__main__":
    unittest.main()

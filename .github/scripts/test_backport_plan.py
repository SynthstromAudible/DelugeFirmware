#! /usr/bin/env python3
"""Unit tests for backport_plan.py and its label definitions.

Run directly with:
    python3 .github/scripts/test_backport_plan.py
"""

import datetime
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import yaml

sys.path.insert(0, str(Path(__file__).resolve().parent))

import backport_plan as bp

GITHUB_DIR = Path(__file__).resolve().parents[1]
LABELS_FILE = GITHUB_DIR / "labels.yml"
WORKFLOW_FILE = GITHUB_DIR / "workflows" / "backport.yml"


def pull(number, labels=(), merged=True, base="main", sha=None):
    return {
        "number": number,
        "title": f"PR {number}",
        "merged_at": "2026-12-01T00:00:00Z" if merged else None,
        "merge_commit_sha": sha or f"sha{number}",
        "base": {"ref": base},
        "labels": [{"name": l} for l in labels],
    }


class FakeGitHub:
    """Answers the `gh api` calls backport_plan.py makes, and records them."""

    def __init__(self, pulls=(), issues=None, commits=None, search=(), backports=()):
        self.pulls = {p["number"]: p for p in pulls}
        self.issues = issues or {}  # PR number -> [(issue number, [labels])]
        self.commits = commits or {}  # sha -> [pull]
        self.search = list(search)
        self.backports = set(backports)  # head branch names with an existing PR
        self.calls = []
        self.failing = set()  # PR numbers whose lookups fail

    def added(self):
        return [(c[3], c[-1]) for c in self.calls if "POST" in c]

    def __call__(self, args):
        self.calls.append(args)
        path = args[1] if args[1] != "-X" else args[3]
        if path == "graphql":
            number = int(args[-1].split("=")[1])
            nodes = [
                {"number": n, "labels": {"nodes": [{"name": l} for l in ls]}}
                for n, ls in self.issues.get(number, [])
            ]
            return json.dumps(
                {
                    "data": {
                        "repository": {
                            "pullRequest": {"closingIssuesReferences": {"nodes": nodes}}
                        }
                    }
                }
            )
        if path == "search/issues":
            self.query = args[args.index("-f") + 1]
            return "\n".join(map(str, self.search))
        if "/commits/" in path:
            return json.dumps(self.commits.get(path.split("/")[-2], []))
        if path.endswith("/pulls"):
            head = next(a for a in args if a.startswith("head="))
            branch = head.split(":", 1)[1]
            return "123\n" if branch in self.backports else ""
        if "/pulls/" in path:
            number = int(path.split("/")[-1])
            if number in self.failing:
                raise subprocess.CalledProcessError(1, "gh", stderr="HTTP 502")
            return json.dumps(self.pulls[number])
        if "POST" in args:
            return ""
        raise AssertionError(f"unexpected call {args}")


def run_main(gh, event_name, event=None, **env):
    with tempfile.TemporaryDirectory() as tmp:
        event_path = Path(tmp) / "event.json"
        event_path.write_text(json.dumps(event or {}))
        output = Path(tmp) / "output"
        environ = {
            "GITHUB_REPOSITORY": "o/r",
            "GITHUB_EVENT_NAME": event_name,
            "GITHUB_EVENT_PATH": str(event_path),
            "GITHUB_OUTPUT": str(output),
            **env,
        }
        log = io.StringIO()
        status = bp.main(
            [], run=gh, environ=environ, today=datetime.date(2026, 12, 7), out=log
        )
        text = output.read_text()
    assert text.startswith("prs=") and text.endswith("\n"), text
    return status, [e["number"] for e in json.loads(text[4:])], log.getvalue()


class BackportLabelsTests(unittest.TestCase):
    def test_maps_affects_to_backport(self):
        self.assertEqual(
            bp.backport_labels([["affects: release/1.3", "area: audio"], []]),
            ["backport: release/1.3"],
        )

    def test_deduplicates_across_issues(self):
        self.assertEqual(
            bp.backport_labels([["affects: release/1.3"], ["affects: release/1.3"]]),
            ["backport: release/1.3"],
        )

    def test_ignores_other_labels(self):
        self.assertEqual(
            bp.backport_labels([["affects: 1.3", "backport: release/1.3"]]), []
        )

    def test_targets(self):
        self.assertEqual(
            bp.targets(["backport: release/1.3", "backport: pr", "backport: conflict"]),
            ["release/1.3"],
        )


class PushTests(unittest.TestCase):
    def test_plans_labelled_merge(self):
        gh = FakeGitHub(
            pulls=[pull(7, ["backport: release/1.3"])], commits={"sha7": [pull(7)]}
        )
        self.assertEqual(
            run_main(gh, "push", {"commits": [{"id": "sha7"}]})[:2], (0, [7])
        )

    def test_unlabelled_merge_is_not_planned(self):
        gh = FakeGitHub(pulls=[pull(7)], commits={"sha7": [pull(7)]})
        self.assertEqual(run_main(gh, "push", {"commits": [{"id": "sha7"}]})[1], [])

    def test_merge_queue_batch(self):
        label = ["backport: release/1.3"]
        gh = FakeGitHub(
            pulls=[pull(7, label), pull(8), pull(9, label)],
            commits={"sha7": [pull(7)], "sha8": [pull(8)], "sha9": [pull(9)]},
        )
        event = {"commits": [{"id": "sha7"}, {"id": "sha8"}, {"id": "sha9"}]}
        self.assertEqual(run_main(gh, "push", event)[1], [7, 9])

    def test_ignores_prs_that_only_contain_the_commit(self):
        # A commit can belong to an open PR, or to a merged PR as one of its own commits.
        gh = FakeGitHub(
            pulls=[pull(7, ["backport: release/1.3"])],
            commits={"abc": [pull(7), pull(8, merged=False, sha="abc")]},
        )
        self.assertEqual(run_main(gh, "push", {"commits": [{"id": "abc"}]})[1], [])

    def test_falls_back_to_after_without_commit_list(self):
        gh = FakeGitHub(
            pulls=[pull(7, ["backport: release/1.3"])], commits={"sha7": [pull(7)]}
        )
        self.assertEqual(run_main(gh, "push", {"commits": [], "after": "sha7"})[1], [7])

    def test_labels_from_closed_issue(self):
        gh = FakeGitHub(
            pulls=[pull(7)],
            commits={"sha7": [pull(7)]},
            issues={7: [(1, ["affects: release/1.3"])]},
        )
        self.assertEqual(run_main(gh, "push", {"commits": [{"id": "sha7"}]})[1], [7])
        self.assertEqual(
            gh.added(),
            [("repos/o/r/issues/7/labels", "labels[]=backport: release/1.3")],
        )

    def test_declined_blocks_labels_from_issues(self):
        gh = FakeGitHub(
            pulls=[pull(7, ["backport: declined"])],
            commits={"sha7": [pull(7)]},
            issues={7: [(1, ["affects: release/1.3"])]},
        )
        self.assertEqual(run_main(gh, "push", {"commits": [{"id": "sha7"}]})[1], [])
        self.assertEqual(gh.added(), [])

    def test_does_not_readd_existing_label(self):
        gh = FakeGitHub(
            pulls=[pull(7, ["backport: release/1.3"])],
            commits={"sha7": [pull(7)]},
            issues={7: [(1, ["affects: release/1.3"])]},
        )
        run_main(gh, "push", {"commits": [{"id": "sha7"}]})
        self.assertEqual(gh.added(), [])


class SweepTests(unittest.TestCase):
    def test_query_window(self):
        gh = FakeGitHub()
        run_main(gh, "schedule", SWEEP_DAYS="3")
        self.assertEqual(
            gh.query, "q=repo:o/r is:pr is:merged base:main merged:>=2026-12-04"
        )

    def test_skips_existing_backport_pr(self):
        label = ["backport: release/1.3"]
        gh = FakeGitHub(
            pulls=[pull(7, label), pull(8, label)],
            search=[7, 8],
            backports={"backport-7-to-release/1.3"},
        )
        self.assertEqual(run_main(gh, "schedule")[1], [8])

    def test_skips_conflicted(self):
        gh = FakeGitHub(
            pulls=[pull(7, ["backport: release/1.3", "backport: conflict"])], search=[7]
        )
        self.assertEqual(run_main(gh, "schedule")[1], [])

    def test_lookup_failure_skips_pr_without_failing(self):
        label = ["backport: release/1.3"]
        gh = FakeGitHub(pulls=[pull(7, label), pull(8, label)], search=[7, 8])
        gh.failing.add(7)
        status, planned, log = run_main(gh, "schedule")
        self.assertEqual((status, planned), (0, [8]))
        self.assertIn("::warning::#7", log)


class DispatchTests(unittest.TestCase):
    def test_retries_conflicted_and_existing(self):
        gh = FakeGitHub(
            pulls=[pull(7, ["backport: release/1.3", "backport: conflict"])],
            backports={"backport-7-to-release/1.3"},
        )
        self.assertEqual(
            run_main(gh, "workflow_dispatch", PR_NUMBER="#7")[:2], (0, [7])
        )

    def test_unmerged_is_not_planned(self):
        gh = FakeGitHub(pulls=[pull(7, ["backport: release/1.3"], merged=False)])
        self.assertEqual(run_main(gh, "workflow_dispatch", PR_NUMBER="7")[1], [])

    def test_lookup_failure_fails_the_run(self):
        gh = FakeGitHub()
        gh.failing.add(7)
        self.assertEqual(run_main(gh, "workflow_dispatch", PR_NUMBER="7")[:2], (1, []))


class DefinitionsTests(unittest.TestCase):
    def test_each_affects_label_has_a_backport_label(self):
        names = {e["name"] for e in yaml.safe_load(LABELS_FILE.read_text())}
        affects = {n for n in names if n.startswith("affects: ")}
        self.assertTrue(affects)
        for name in affects:
            with self.subTest(name=name):
                self.assertIn(name.replace("affects: ", "backport: "), names)

    def test_branch_name_matches_workflow(self):
        workflow = yaml.safe_load(WORKFLOW_FILE.read_text())
        step = next(
            s
            for s in workflow["jobs"]["backport"]["steps"]
            if s.get("uses", "").startswith("korthout/backport-action")
        )
        self.assertEqual(
            step["with"]["branch_name"],
            bp.BRANCH.replace("{number}", "${pull_number}").replace(
                "{target}", "${target_branch}"
            ),
        )


if __name__ == "__main__":
    unittest.main()

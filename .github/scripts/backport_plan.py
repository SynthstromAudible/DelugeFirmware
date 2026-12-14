#! /usr/bin/env python3
"""Decide which merged PRs the backport workflow should cherry-pick.

Run by .github/workflows/backport.yml. Writes `prs=<JSON list>` to $GITHUB_OUTPUT, one
entry ({number, title, merge_sha}) per PR to backport; the workflow runs the backport
action once per entry.

Where the candidates come from depends on the triggering event:
  push               the PRs whose merge produced the pushed commits on main
  schedule           every PR merged into main in the last SWEEP_DAYS days (default 14),
                     so anything a failed or skipped run missed is picked up later
  workflow_dispatch  the PR in $PR_NUMBER, unconditionally (manual retry)

For each candidate, the issues it closes are checked first: an `affects: release/X.Y`
label on one of them adds `backport: release/X.Y` to the PR, unless the PR is labelled
`backport: declined`. Labels are only ever added. A PR is then planned if it has a
`backport: release/X.Y` label. Except for workflow_dispatch, PRs labelled
`backport: conflict` (need a manual cherry-pick) and PRs that already have a backport PR
for every target are skipped.

Requires an authenticated `gh` (GH_TOKEN).
"""

from __future__ import annotations

import argparse
import datetime
import json
import os
import re
import subprocess
import sys
from collections.abc import Callable, Mapping
from pathlib import Path

BASE = "main"
AFFECTS = re.compile(r"^affects: (release/\d+\.\d+)$")
TARGET = re.compile(r"^backport: (release/\d+\.\d+)$")
DECLINED = "backport: declined"
CONFLICT = "backport: conflict"
# Must match `branch_name` in backport.yml.
BRANCH = "backport-{number}-to-{target}"

QUERY = """
query($owner: String!, $repo: String!, $number: Int!) {
  repository(owner: $owner, name: $repo) {
    pullRequest(number: $number) {
      closingIssuesReferences(first: 20) {
        nodes { number labels(first: 50) { nodes { name } } }
      }
    }
  }
}
"""

Run = Callable[[list[str]], str]


def run_gh(args: list[str]) -> str:
    return subprocess.run(
        ["gh", *args], check=True, capture_output=True, text=True
    ).stdout


def warn(message: str, out) -> None:
    print(f"::warning::{message}", file=out)


def backport_labels(issue_labels: list[list[str]]) -> list[str]:
    """`backport:` labels for the `affects:` labels across the closed issues, deduplicated."""
    wanted: list[str] = []
    for labels in issue_labels:
        for name in labels:
            match = AFFECTS.match(name)
            if match and f"backport: {match[1]}" not in wanted:
                wanted.append(f"backport: {match[1]}")
    return wanted


def targets(labels: list[str]) -> list[str]:
    """Release branches named by `backport: release/X.Y` labels."""
    return [m[1] for m in map(TARGET.match, labels) if m]


def push_candidates(event: dict, repo: str, run: Run) -> list[int]:
    """PRs merged into main by the pushed commits.

    The merge queue can land several PRs in one push. A commit is credited to a PR only
    if it is that PR's merge commit, not merely one of the PR's own commits.
    """
    shas = [c["id"] for c in event.get("commits") or []] or [event["after"]]
    numbers: list[int] = []
    for sha in shas:
        for pr in json.loads(run(["api", f"repos/{repo}/commits/{sha}/pulls"])):
            if (
                pr.get("merged_at")
                and pr.get("merge_commit_sha") == sha
                and pr["base"]["ref"] == BASE
                and pr["number"] not in numbers
            ):
                numbers.append(pr["number"])
    return numbers


def sweep_candidates(repo: str, days: int, today: datetime.date, run: Run) -> list[int]:
    """PRs merged into main in the last `days` days."""
    since = (today - datetime.timedelta(days=days)).isoformat()
    query = f"repo:{repo} is:pr is:merged base:{BASE} merged:>={since}"
    output = run(
        [
            "api",
            "-X",
            "GET",
            "search/issues",
            "--paginate",
            "-f",
            f"q={query}",
            "-f",
            "per_page=100",
            "--jq",
            ".items[].number",
        ]
    )
    return [int(n) for n in output.split()]


def request_from_issues(
    number: int, repo: str, labels: list[str], run: Run, out
) -> list[str]:
    """Add `backport:` labels for the issues the PR closes; return the PR's labels after."""
    if DECLINED in labels:
        print(f"#{number}: backport declined, not adding labels from issues", file=out)
        return labels
    owner, name = repo.split("/")
    data = json.loads(
        run(
            [
                "api",
                "graphql",
                "-f",
                f"query={QUERY}",
                "-f",
                f"owner={owner}",
                "-f",
                f"repo={name}",
                "-F",
                f"number={number}",
            ]
        )
    )
    issues = data["data"]["repository"]["pullRequest"]["closingIssuesReferences"][
        "nodes"
    ]
    wanted = backport_labels(
        [[l["name"] for l in issue["labels"]["nodes"]] for issue in issues]
    )
    for label in wanted:
        if label in labels:
            continue
        run(
            [
                "api",
                "-X",
                "POST",
                f"repos/{repo}/issues/{number}/labels",
                "-f",
                f"labels[]={label}",
            ]
        )
        print(f"#{number}: added {label}", file=out)
        labels = [*labels, label]
    return labels


def has_backport_pr(number: int, target: str, repo: str, run: Run) -> bool:
    """Whether a backport PR (open, closed or merged) exists for this PR and target."""
    owner = repo.split("/")[0]
    head = f"{owner}:{BRANCH.format(number=number, target=target)}"
    output = run(
        [
            "api",
            "-X",
            "GET",
            f"repos/{repo}/pulls",
            "-f",
            "state=all",
            "-f",
            f"head={head}",
            "--jq",
            ".[].number",
        ]
    )
    return bool(output.split())


def plan_pr(number: int, repo: str, force: bool, run: Run, out) -> dict | None:
    """The matrix entry for one PR, or None if there is nothing to backport."""
    pr = json.loads(run(["api", f"repos/{repo}/pulls/{number}"]))
    if not pr.get("merged_at") or pr["base"]["ref"] != BASE:
        print(f"#{number}: not merged into {BASE}, skipping", file=out)
        return None
    labels = [l["name"] for l in pr["labels"]]
    try:
        labels = request_from_issues(number, repo, labels, run, out)
    except subprocess.CalledProcessError as error:
        # Labels from issues are a convenience; never block an explicit backport on them.
        warn(
            f"#{number}: labels from closed issues: {error} {error.stderr or ''}".strip(),
            out,
        )

    wanted = targets(labels)
    if not wanted:
        return None
    if not force:
        if CONFLICT in labels:
            print(
                f"#{number}: labelled {CONFLICT!r}, needs a manual backport", file=out
            )
            return None
        wanted = [t for t in wanted if not has_backport_pr(number, t, repo, run)]
        if not wanted:
            print(f"#{number}: already has backport PRs", file=out)
            return None
    print(f"#{number}: backport to {', '.join(wanted)}", file=out)
    return {"number": number, "title": pr["title"], "merge_sha": pr["merge_commit_sha"]}


def main(
    argv: list[str] | None = None,
    run: Run = run_gh,
    environ: Mapping[str, str] = os.environ,
    today: datetime.date | None = None,
    out=sys.stdout,
) -> int:
    argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    ).parse_args(argv)

    repo = environ["GITHUB_REPOSITORY"]
    event_name = environ["GITHUB_EVENT_NAME"]
    force = event_name == "workflow_dispatch"

    if event_name == "push":
        event = json.loads(Path(environ["GITHUB_EVENT_PATH"]).read_text())
        candidates = push_candidates(event, repo, run)
    elif event_name == "schedule":
        days = int(environ.get("SWEEP_DAYS") or 14)
        candidates = sweep_candidates(
            repo, days, today or datetime.datetime.now(datetime.UTC).date(), run
        )
    elif event_name == "workflow_dispatch":
        candidates = [int(environ["PR_NUMBER"].strip().lstrip("#"))]
    else:
        raise SystemExit(f"unsupported event {event_name!r}")

    planned: list[dict] = []
    failed = False
    for number in candidates:
        try:
            entry = plan_pr(number, repo, force, run, out)
        except subprocess.CalledProcessError as error:
            # Keep going; the nightly sweep retries anything skipped here.
            warn(f"#{number}: {error} {error.stderr or ''}".strip(), out)
            failed = True
            continue
        if entry:
            planned.append(entry)

    output = environ.get("GITHUB_OUTPUT")
    if output:
        with open(output, "a") as f:
            f.write(f"prs={json.dumps(planned)}\n")
    else:
        print(json.dumps(planned, indent=2), file=out)
    # A manual run that could not even look at its PR should fail visibly.
    return 1 if failed and force else 0


if __name__ == "__main__":
    sys.exit(main())

#! /usr/bin/env python3
"""Label a pull request from its description and leave one self-updating checklist comment.

Run by the workflow_run job in .github/workflows/label-prs.yml. Finds the open PRs whose
head is $HEAD_OWNER:$HEAD_BRANCH at commit $HEAD_SHA (the triggering run's head), writes
their numbers to $GITHUB_OUTPUT as `numbers` for actions/labeler, and for each one adds
the `type:` label for the ticked "Type of change" box and creates or edits a single
comment listing anything missing from the description. Never blocks a PR, skips drafts
and bots, and only adds labels from a fixed mapping.

Requires an authenticated `gh` (GH_TOKEN).
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from collections.abc import Callable, Mapping

MARKER = "<!-- pr-checklist -->"
BOT_LOGIN = "github-actions[bot]"

SUMMARY = "Summary"
TYPE_SECTION = "Type of change"
TEST_SECTION = "What to test"

# Checkbox text in .github/PULL_REQUEST_TEMPLATE.md -> label.
TYPE_LABELS = {
    "Bug fix": "type: fix",
    "New feature or changed behavior": "type: feature",
    "Refactor (no behavior change)": "type: refactor",
    "Chore (build, CI, docs, tooling)": "type: chore",
}

SECTION = re.compile(r"^## (.+?)[ \t\r]*$", re.MULTILINE)
# An unclosed comment runs to the end of the section.
HTML_COMMENT = re.compile(r"<!--.*?(?:-->|\Z)", re.DOTALL)
CHECKBOX = re.compile(r"^[ \t]*[-*][ \t]+\[([ xX])\][ \t]+(.+?)[ \t\r]*$", re.MULTILINE)


def parse_sections(body: str | None) -> dict[str, str]:
    """Heading -> text with HTML comments removed. The first occurrence of a heading wins."""
    parts = SECTION.split(body or "")  # [preamble, heading, text, heading, text, ...]
    sections: dict[str, str] = {}
    for heading, text in zip(parts[1::2], parts[2::2]):
        sections.setdefault(heading, HTML_COMMENT.sub("", text).strip())
    return sections


def checked_types(sections: dict[str, str]) -> list[str]:
    """`type:` labels for the ticked boxes, in template order."""
    ticked = {
        text
        for mark, text in CHECKBOX.findall(sections.get(TYPE_SECTION, ""))
        if mark.lower() == "x"
    }
    return [label for text, label in TYPE_LABELS.items() if text in ticked]


def problems(sections: dict[str, str], has_type_label: bool) -> list[str]:
    found = []
    if not has_type_label:
        count = len(checked_types(sections))
        if count == 0:
            found.append("Tick one box under **Type of change**.")
        elif count > 1:
            found.append(
                "More than one box is ticked under **Type of change**; please keep just one."
            )
    if not sections.get(SUMMARY):
        found.append("Add a short **Summary** of what changes and why.")
    if not sections.get(TEST_SECTION):
        found.append(
            "Add **What to test**: the areas touched and a short test manual (or N/A for docs-only changes)."
        )
    return found


def comment_body(found: list[str]) -> str:
    if not found:
        return f"{MARKER}\nThanks, the PR description looks complete."
    bullets = "\n".join(f"- {item}" for item in found)
    return (
        f"{MARKER}\nThanks for the PR! A few things would help reviewers:\n\n{bullets}\n\n"
        "This comment updates itself when you edit the description."
    )


def run_gh(args: list[str]) -> str:
    return subprocess.run(
        ["gh", *args], check=True, capture_output=True, text=True
    ).stdout


def find_comment(
    run: Callable[[list[str]], str], repo: str, number: int
) -> tuple[int, str] | None:
    """The id and body of this script's checklist comment, if it already exists."""
    output = run(
        [
            "api",
            "--paginate",
            f"repos/{repo}/issues/{number}/comments",
            "--jq",
            (
                f'.[] | select(.user.login == "{BOT_LOGIN}"'
                f' and (.body | startswith("{MARKER}"))) | {{id, body}} | @json'
            ),
        ]
    )
    for line in output.splitlines():
        if line.strip():
            found = json.loads(line)
            return found["id"], found["body"]
    return None


def find_prs(
    run: Callable[[list[str]], str], repo: str, owner: str, branch: str, sha: str
) -> list[dict]:
    """The open PRs into `repo` from `owner:branch` whose head is still `sha`.

    Checking the commit drops a run that finished after a newer push; the newer push's
    run handles the PR instead.
    """
    output = run(
        [
            "api",
            "-X",
            "GET",
            "--paginate",
            f"repos/{repo}/pulls",
            "-f",
            "state=open",
            "-f",
            f"head={owner}:{branch}",
            "--jq",
            ".[] | @json",
        ]
    )
    prs = [json.loads(line) for line in output.splitlines() if line.strip()]
    return [pr for pr in prs if pr["head"]["sha"] == sha]


def write_output(environ: Mapping[str, str], name: str, lines: list[str]) -> None:
    if path := environ.get("GITHUB_OUTPUT"):
        with open(path, "a") as output:
            output.write(f"{name}<<EOF\n" + "".join(f"{l}\n" for l in lines) + "EOF\n")


def main(
    argv: list[str] | None = None,
    run: Callable[[list[str]], str] = run_gh,
    environ: Mapping[str, str] = os.environ,
    out=sys.stdout,
) -> int:
    argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    ).parse_args(argv)

    repo = environ["GITHUB_REPOSITORY"]
    head = environ["HEAD_OWNER"], environ["HEAD_BRANCH"], environ["HEAD_SHA"]
    try:
        prs = find_prs(run, repo, *head)
    except subprocess.CalledProcessError as error:
        print(f"::warning::{error} {error.stderr or ''}".strip(), file=out)
        return 0
    if not prs:
        print("No open PR at {}:{} {}, skipping".format(*head), file=out)
    write_output(environ, "numbers", [str(pr["number"]) for pr in prs])

    for pr in prs:
        number = pr["number"]
        if pr.get("draft") or pr["user"]["type"] == "Bot":
            print(f"#{number}: draft or bot PR, skipping", file=out)
            continue
        try:
            update_pr(pr, repo, run, out)
        except subprocess.CalledProcessError as error:
            # Never fail the job over a PR description; the log has the details.
            print(
                f"::warning::#{number}: {error} {error.stderr or ''}".strip(), file=out
            )
    return 0


def update_pr(pr: dict, repo: str, run: Callable[[list[str]], str], out) -> None:
    number = pr["number"]
    sections = parse_sections(pr.get("body"))
    # The PR listing can be stale after a quick second edit, so ask for the current labels.
    current = run(["api", f"repos/{repo}/issues/{number}/labels", "--jq", ".[].name"])
    has_type_label = any(name.startswith("type: ") for name in current.splitlines())
    chosen = checked_types(sections)
    if not has_type_label and len(chosen) == 1:
        run(
            [
                "api",
                "-X",
                "POST",
                f"repos/{repo}/issues/{number}/labels",
                "-f",
                f"labels[]={chosen[0]}",
            ]
        )
        print(f"#{number}: added {chosen[0]}", file=out)
        has_type_label = True

    found = problems(sections, has_type_label)
    text = comment_body(found)
    existing = find_comment(run, repo, number)
    if existing is None:
        if found:  # never open with a thank-you
            run(
                [
                    "api",
                    "-X",
                    "POST",
                    f"repos/{repo}/issues/{number}/comments",
                    "-f",
                    f"body={text}",
                ]
            )
            print(f"#{number}: posted checklist comment", file=out)
    elif existing[1] != text:
        run(
            [
                "api",
                "-X",
                "PATCH",
                f"repos/{repo}/issues/comments/{existing[0]}",
                "-f",
                f"body={text}",
            ]
        )
        print(f"#{number}: updated checklist comment", file=out)


if __name__ == "__main__":
    sys.exit(main())

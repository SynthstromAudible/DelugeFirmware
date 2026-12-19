"""Which entries a tests/registry.toml change touches: the expanded entries of two registry texts compared.
See tests/README.md, Selecting by change, and test_registry_diff.py."""

from dataclasses import dataclass

import harness_registry as hr
import tomllib


@dataclass
class RegistryDiff:
    """The names of the entries added or changed, and the widening message when the change can move every
    selection."""

    changed: set[str]
    widen: str | None


def _expanded(text: str) -> tuple[dict, dict[str, dict]]:
    raw = tomllib.loads(text)
    return raw, {e["name"]: e for e in hr.expand(raw)}


def diff(old_text: str | None, new_text: str) -> RegistryDiff:
    """`new_text` against `old_text`, both whole tests/registry.toml texts; `old_text` is None when the merge base has
    no registry. An entry is compared expanded, so a template or variant edit changes the entries it reaches."""
    try:
        if old_text is None:
            raise ValueError("no registry")
        old_raw, old = _expanded(old_text)
    except (ValueError, KeyError, tomllib.TOMLDecodeError):
        return RegistryDiff(
            set(),
            "--since: the merge base's tests/registry.toml does not load: running the whole selection",
        )
    new_raw, new = _expanded(new_text)
    if any(old_raw.get(t) != new_raw.get(t) for t in hr.AREA_TABLES):
        return RegistryDiff(
            set(),
            "--since: tests/registry.toml changes the selection tables: running the whole selection",
        )
    return RegistryDiff({n for n, e in new.items() if old.get(n) != e}, None)

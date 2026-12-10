"""Stage the device image's installable form, `deluge.uf2`, with deluge-sdk's own packer (`cargo deluge uf2`).

The packer is the SDK's, from the checkout the build's SDK crates come from (local-sdk.toml's, else cargo's git
checkout of the pinned revision), so the image format and the loader that reads it are one version. It is built
for the host without its `serial` feature, which needs no libudev.
"""

from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path


def sdk_root_from_metadata(metadata_json: str) -> Path:
    """The deluge-sdk checkout: the directory two above deluge-bsp's manifest (crates/deluge-bsp/Cargo.toml)."""
    for package in json.loads(metadata_json)["packages"]:
        if package["name"] == "deluge-bsp":
            return Path(package["manifest_path"]).parents[2]
    raise LookupError("cargo metadata names no deluge-bsp package")


def host_triple(rustc_vv: str) -> str:
    """The `host:` triple from `rustc -vV` output."""
    for line in rustc_vv.splitlines():
        if line.startswith("host: "):
            return line.removeprefix("host: ").strip()
    raise LookupError("rustc -vV printed no host line")


def uf2_command(
    sdk: Path, target_dir: Path, host: str, elf: Path, out: Path
) -> list[str]:
    return [
        "cargo", "run", "--quiet", "--release", "--locked", "--no-default-features",
        "--manifest-path", str(sdk / "tools/cargo-deluge/Cargo.toml"),
        "--target-dir", str(target_dir),
        "--target", host,
        "--", "deluge", "uf2", str(elf), "-o", str(out),
    ]  # fmt: skip


def stage(root: Path, config_args: list[str], elf: Path, out: Path) -> int:
    """Write `out` from `elf`; 0 on success."""
    try:
        meta = subprocess.run(
            ["cargo", *config_args, "metadata", "--format-version", "1"],
            cwd=root, capture_output=True, text=True, check=True,
        ).stdout  # fmt: skip
        sdk = sdk_root_from_metadata(meta)
        host = host_triple(
            subprocess.run(
                ["rustc", "-vV"], capture_output=True, text=True, check=True
            ).stdout
        )
    except subprocess.CalledProcessError as e:
        print(
            f"stage: cannot find deluge-sdk's packer: {e}\n{e.stderr or ''}",
            file=sys.stderr,
        )
        return 1
    except (LookupError, FileNotFoundError) as e:
        print(f"stage: cannot find deluge-sdk's packer: {e}", file=sys.stderr)
        return 1
    manifest = sdk / "tools/cargo-deluge/Cargo.toml"
    if not manifest.is_file():
        print(
            f"stage: deluge-sdk at {sdk} has no v2 packer (tools/cargo-deluge)",
            file=sys.stderr,
        )
        return 1
    cmd = uf2_command(sdk, root / "target" / "cargo-deluge", host, elf, out)
    try:
        return subprocess.run(cmd, cwd=root, check=False).returncode
    except FileNotFoundError as e:
        print(f"stage: cannot run cargo: {e}", file=sys.stderr)
        return 1

"""deluge-sdk's own tools, run from the checkout the firmware's SDK crates come from (local-sdk.toml's, else cargo's
git checkout of the pinned revision), so a tool and the crates it reads or writes for are one version. A tool is built
for the host from cargo-deluge's manifest there, with the SDK's own lockfile.
"""

from __future__ import annotations

import json
import subprocess
from pathlib import Path


class SdkToolError(RuntimeError):
    """The SDK checkout or its tool cannot be found; the message says why."""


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


def find_sdk(root: Path, config_args: list[str]) -> tuple[Path, str]:
    """The SDK checkout the workspace at @p root builds against, read with @p config_args (local-sdk.toml's override
    when the tree has one), and the host triple to build its tools for."""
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
        raise SdkToolError(f"{e}\n{e.stderr or ''}") from e
    except (LookupError, FileNotFoundError) as e:
        raise SdkToolError(str(e)) from e
    if not (sdk / "tools/cargo-deluge/Cargo.toml").is_file():
        raise SdkToolError(f"deluge-sdk at {sdk} has no tools/cargo-deluge")
    return sdk, host


def _cargo_flags(
    sdk: Path, target_dir: Path, host: str, features: list[str] | None
) -> list[str]:
    chosen = [] if features is None else ["--no-default-features"]
    if features:
        chosen += ["--features", ",".join(features)]
    return [
        "--quiet", "--release", "--locked", *chosen,
        "--manifest-path", str(sdk / "tools/cargo-deluge/Cargo.toml"),
        "--target-dir", str(target_dir),
        "--target", host,
    ]  # fmt: skip


def cargo_deluge_build_command(
    sdk: Path, target_dir: Path, host: str, features: list[str] | None
) -> list[str]:
    """Builds the tool `cargo_deluge_command` runs, to `cargo_deluge_binary(target_dir, host)`."""
    return ["cargo", "build", *_cargo_flags(sdk, target_dir, host, features)]


def cargo_deluge_binary(target_dir: Path, host: str) -> Path:
    """The tool `cargo_deluge_build_command` builds."""
    return target_dir / host / "release" / "cargo-deluge"


def cargo_deluge_command(
    sdk: Path, target_dir: Path, host: str, args: list[str], features: list[str] | None
) -> list[str]:
    """`cargo deluge <args>`, built from @p sdk into @p target_dir for @p host: with the tool's default features when
    @p features is None, else with exactly those."""
    return [
        "cargo",
        "run",
        *_cargo_flags(sdk, target_dir, host, features),
        "--",
        "deluge",
        *args,
    ]

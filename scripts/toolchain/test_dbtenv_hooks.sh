#!/usr/bin/env bash
# Unit test for dbtenv_is_main_checkout: hooks are installed only from the main checkout, never from a
# linked worktree, whose toolchain would vanish with it. Pure bash and git, no network.
set -u

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd -P)"

FAILS=0
fail() { echo "FAIL: $1"; FAILS=$((FAILS + 1)); }
pass() { echo "ok: $1"; }

DBTENV_LIB_ONLY=1 . "$REPO_ROOT/scripts/toolchain/dbtenv.sh"
unset GIT_DIR GIT_WORK_TREE GIT_COMMON_DIR GIT_INDEX_FILE

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
git -c init.defaultBranch=main init -q "$WORK/main"
git -C "$WORK/main" -c user.name=t -c user.email=t@example.invalid commit -q --allow-empty -m init
git -C "$WORK/main" worktree add -q "$WORK/linked" -b linked
mkdir -p "$WORK/main/sub" "$WORK/plain"

(cd "$WORK/main" && dbtenv_is_main_checkout) && pass "main checkout installs" || fail "main checkout refused"
(cd "$WORK/main/sub" && dbtenv_is_main_checkout) && pass "main checkout subdirectory installs" \
	|| fail "main checkout subdirectory refused"
(cd "$WORK/linked" && dbtenv_is_main_checkout) && fail "linked worktree would install" \
	|| pass "linked worktree skips"
(cd "$WORK/plain" && dbtenv_is_main_checkout) && pass "outside git installs" || fail "outside git refused"

[ "$FAILS" -eq 0 ] && echo "PASS" || { echo "$FAILS failure(s)"; exit 1; }

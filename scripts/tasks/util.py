import fileinput
import multiprocessing
import os
import shutil
import site
import subprocess
import sys
import sysconfig
import time
from collections.abc import Mapping
from functools import partial
from pathlib import Path


def install_rtmidi():
    for base in site.getsitepackages():
        stale = Path(base) / "rtmidi"
        if stale.exists():
            if stale.is_dir():
                shutil.rmtree(stale, ignore_errors=True)
            else:
                stale.unlink(missing_ok=True)

    env = os.environ.copy()
    cert = None
    try:
        import certifi

        cert = certifi.where()
    except (ImportError, AttributeError):
        for candidate in (
            "/etc/ssl/cert.pem",
            "/etc/ssl/certs/ca-certificates.crt",
            "/etc/pki/tls/certs/ca-bundle.crt",
            "/private/etc/ssl/cert.pem",
        ):
            if os.path.exists(candidate):
                cert = candidate
                break
    if cert:
        env["SSL_CERT_FILE"] = cert
        env["REQUESTS_CA_BUNDLE"] = cert

    subprocess.check_call(
        [
            sys.executable,
            "-m",
            "pip",
            "install",
            "--no-cache-dir",
            "--force-reinstall",
            "python-rtmidi==1.5.8",
        ],
        env=env,
    )


def install_pyserial():
    subprocess.check_call([sys.executable, "-m", "pip", "install", "pyserial==3.5"])


def run(args, redirect_input: bool = True, redirect_output: bool = True):
    # start child process
    process = subprocess.run(
        args,
        stdout=(sys.stdout if redirect_output else None),
        stdin=(sys.stdin if redirect_input else None),
        stderr=(sys.stderr if redirect_output else None),
        env=os.environ,
        check=False,
    )

    return process.returncode


def run_get_output(args):
    return (
        subprocess.run(args, stdout=subprocess.PIPE, check=False)
        .stdout.decode()
        .strip()
    )


def find_cmd_with_fallback(cmd: str, fallback: str | None = None):
    if not fallback:
        fallback = cmd
    which_result = shutil.which(cmd)
    if which_result:
        return which_result
    else:
        return fallback


def cargo_target_dir(root: Path, env: Mapping[str, str]) -> Path:
    """The target directory cargo builds into: CARGO_TARGET_DIR when `env` sets one (relative to `root`, where the
    tasks run cargo), else the workspace's target/. `dbt test` sets it for its harnesses, so a task run under it finds
    what cargo built there, not a stale copy in target/."""
    return root / (env.get("CARGO_TARGET_DIR") or "target")


def toolchain_llvm_tool(name: str) -> str:
    """The dbt toolchain's LLVM tool `name` (Arm Toolchain for Embedded's bin/): DBT_TOOLCHAIN_PATH's toolchain when
    that is set (a worktree shares its clone's), else the checkout's."""
    exe = ".exe" if os.name == "nt" else ""
    current = (
        Path(os.environ.get("DBT_TOOLCHAIN_PATH") or get_git_root())
        / "toolchain/current"
    )
    return str(current / "atfe/bin" / f"{name}{exe}")


def absolute_path_str(path: str):
    return str(Path(path).absolute())


def get_header_and_source_files(path: Path, recursive: bool):
    glob = path.rglob if recursive else path.glob
    globs = [
        glob("*.cc"),
        glob("*.hh"),
        glob("*.[ch]xx"),
        glob("*.[ch]pp"),
        glob("*.[ch]"),
    ]
    return [file for files in globs for file in list(files)]


def prepend_file(text: str, path: Path) -> None:
    with fileinput.FileInput(path.absolute(), inplace=1) as file:
        for linenum, line in enumerate(file):
            if linenum == 0:
                print(text)
                print(line.rstrip())
            else:
                print(line.rstrip())


def convert_path_if_mingw(path: str) -> str:
    if sysconfig.get_platform().startswith("mingw"):
        path = run_get_output(["cygpath", "-w", path])
    return path


def get_git_root() -> Path:
    git_root = run_get_output(["git", "rev-parse", "--show-toplevel"])
    git_root = convert_path_if_mingw(git_root)
    return Path(git_root)


def configured_runtimes(build_dir: Path) -> str:
    """The device runtimes (DELUGE_RUNTIMES) the C++ tree at @p build_dir was configured with: "gnu" for a tree
    configured before the setting existed (its objects were compiled against GCC's headers), "llvm", the default, for
    no tree yet."""
    cache = Path(build_dir) / "CMakeCache.txt"
    if cache.is_file():
        for line in cache.read_text().splitlines():
            if line.startswith("DELUGE_RUNTIMES:"):
                return line.split("=", 1)[-1].strip()
        return "gnu"
    return "llvm"


# from https://stackoverflow.com/a/34482761
def progressbar(it, prefix: str, size: int = 60, out=sys.stdout):
    count = len(it)

    def show(j):
        x = int(size * j / count)
        print(
            f"{prefix}[{'#' * x}{('-' * (size - x))}] {j}/{count}",
            end="\r",
            file=out,
            flush=True,
        )

    show(0)
    for i, item in enumerate(it):
        yield item
        show(i + 1)
    print(flush=True, file=out)


def do_parallel(func, it):
    pool = multiprocessing.Pool()
    result = pool.map_async(func, it)
    while not result.ready():
        time.sleep(1)
    pool.close()
    pool.join()

    return result.get()


class Counter:
    def __init__(self, initval=0):
        self.val = multiprocessing.RawValue("i", initval)
        self.lock = multiprocessing.Lock()

    def increment(self):
        with self.lock:
            self.val.value += 1

    @property
    def value(self):
        return self.val.value


## Multiprocessing


def init_globals(cntr):
    global counter
    counter = cntr


def call_and_increment(func, arg):
    result = func(arg)
    counter.increment()
    return result


def do_parallel_progressbar(func, it, prefix: str, size: int = 60, out=sys.stdout):
    count = len(it)

    def show(j):
        x = int(size * j / count)
        print(
            f"{prefix}[{'#' * x}{('-' * (size - x))}] {j}/{count}",
            end="\r",
            file=out,
            flush=True,
        )

    show(0)

    counter = Counter()
    pool = multiprocessing.Pool(
        multiprocessing.cpu_count(), initializer=init_globals, initargs=(counter,)
    )
    result = pool.map_async(partial(call_and_increment, func), it)
    while not result.ready():
        show(counter.value)
        time.sleep(0.1)
    show(counter.value)
    pool.close()
    pool.join()
    print(flush=True, file=out)
    return result.get()


# Environment extraction
# from https://stackoverflow.com/a/2214292
def get_environment_from_batch_command(env_cmd, initial=None):
    """
    Take a command (either a single command or list of arguments)
    and return the environment created after running that command.
    Note that if the command must be a batch file or .cmd file, or the
    changes to the environment will not be captured.

    If initial is supplied, it is used as the initial environment passed
    to the child process.
    """
    if not isinstance(env_cmd, (list, tuple)):
        env_cmd = [env_cmd]

    # construct the command that will alter the environment
    env_cmd = subprocess.list2cmdline(env_cmd)

    # construct a cmd.exe command to do accomplish this
    cmd = f"cmd.exe /c {env_cmd} && set"

    # launch the process
    proc = subprocess.run(cmd, capture_output=True, env=initial, text=True, check=False)

    result = {}

    for line in proc.stdout.splitlines():
        k, v = line.rstrip().split("=", 1)
        result[k] = v

    return result


def get_dbt_version():
    return open(get_git_root() / "toolchain" / "REQUIRED_VERSION").readline().rstrip()


def ensure_midi_port(type, midi, port, default_port_index=0, prefer=None):
    # The Deluge's first port (Deluge MIDI) unless told otherwise; the second is its MPE port, the third its SysEx
    # port. A tool that names a port to `prefer` ("Deluge SysEx") gets it by name; where the names are lost (Windows
    # 10's class driver lists "Deluge", "MIDIIN2 (Deluge)", ...) the third of three Deluge ports; on firmware with
    # fewer ports, the first. With two Deluges plugged in (six ports, names lost) it cannot tell: pass the port.
    if port is None:
        deluge_ports = []
        for i, p in enumerate(midi.get_ports()):
            if "DELUGE" in str(p).upper():
                deluge_ports.append(i)

        named = [
            i
            for i in deluge_ports
            if prefer is not None and prefer.upper() in str(midi.get_ports()[i]).upper()
        ]
        if named:
            port = named[0]
        elif prefer is not None and len(deluge_ports) == 3:
            port = deluge_ports[2]
        elif len(deluge_ports) > 0:
            port = deluge_ports[default_port_index]

    if port is None:
        note(
            f"Could not identify {type.strip()} port for Deluge. Aborting.",
        )
        sys.exit(1)
    else:
        # Report ports to stderr so the logs remain separate.
        note(f"# MIDI {type} {port}: {midi.get_port_name(port)}")
    return port


def report_available_midi_ports(type, midi):
    print(f"\nAvailable MIDI {type} ports:")
    any = False
    for i, p in enumerate(midi.get_ports()):
        print(f"  {i}. {p}")
        any = True
    if not any:
        print("  none")


def note(message):
    # Let's assume stdout is piped to a file, and put all
    # interactive notices to stderr.
    print(message, file=sys.stderr)

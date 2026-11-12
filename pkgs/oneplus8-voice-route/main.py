"""Supervise the qualified call route executor independently of dialer windows."""

import argparse
import fcntl
import importlib.util
import json
import os
import pwd
import signal
import socket
import sys
from pathlib import Path

from hardware import Hardware, read_root_json
from server import serve_connection


def module(name, path):
    # The paired package's sibling imports must resolve from its own directory,
    # just as they do when that package runs its normal script entry point.
    sys.path.insert(0, str(Path(path).parent))
    spec = importlib.util.spec_from_file_location(name, path)
    value = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(value)
    return value


def set_endpoint_owner(endpoint, uid):
    # The root-owned directory prevents replacement; only this user may connect.
    # This also works for an existing desktop session with unchanged groups.
    os.chown(endpoint, uid, -1)
    endpoint.chmod(0o600)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qualification", required=True)
    parser.add_argument("--manifest", required=True)
    owner = parser.add_mutually_exclusive_group(required=True)
    owner.add_argument("--user")
    owner.add_argument("--uid", type=int)
    parser.add_argument("--directory", default="/run/oneplus8-voice-route")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if args.user:
        args.uid = pwd.getpwnam(args.user).pw_uid
    if os.geteuid() or args.uid <= 0:
        raise RuntimeError("A root service and explicit desktop user are required")
    os.umask(0o077)
    os.environ["XDG_RUNTIME_DIR"] = f"/run/user/{args.uid}"
    directory = Path(args.directory)
    args.state = str(directory / "state.json")
    args.bridge_script = "@bridge@/share/oneplus8-voice-pipewire/bridge.py"
    args.library = "@alsa@/lib/libasound.so.2"
    bridge = module("bridge", args.bridge_script)
    runtime = module("runtime", "@runtime@/share/oneplus8-voice-runtime/runtime.py")
    if args.check:
        Hardware(runtime, bridge, args)
        print(json.dumps({"qualified": True, "pcm_opened": False}))
        return 0
    directory.mkdir(mode=0o711, exist_ok=True)
    directory.chmod(0o711)
    with (directory / "lock").open("w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if Path(args.state).exists():
            previous = read_root_json(args.state)
            if previous.get("clean") is not True:
                # The exclusive route lock is held. Qualify the new owner and the
                # old generation's retirement without replaying old mixer controls
                # or declaring that the interrupted cleanup completed.
                Hardware(runtime, bridge, args).require_retired(previous)
        stopped = False

        def stop(signum, frame):
            nonlocal stopped
            stopped = True
            raise InterruptedError("Route executor stopping")

        signal.signal(signal.SIGTERM, stop)
        signal.signal(signal.SIGINT, stop)
        endpoint = directory / "control"
        endpoint.unlink(missing_ok=True)
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as server:
                server.bind(str(endpoint))
                set_endpoint_owner(endpoint, args.uid)
                server.listen(1)
                server.settimeout(1)
                runtime.notify(
                    "READY=1\nSTATUS=Call route executor awaiting its audio owner"
                )
                while not stopped:
                    try:
                        connection, _ = server.accept()
                    except TimeoutError:
                        continue
                    with connection:
                        try:
                            hardware = Hardware(runtime, bridge, args)
                        except (OSError, RuntimeError, ValueError, KeyError):
                            continue
                        serve_connection(connection, hardware, args.uid)
        except InterruptedError:
            pass
        finally:
            endpoint.unlink(missing_ok=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

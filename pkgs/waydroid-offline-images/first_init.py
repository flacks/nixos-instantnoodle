#!/usr/bin/env python3
"""Explicit first initialization for a freshly staged OnePlus 8 work directory."""

import argparse
import ctypes
import fcntl
import logging
import os
import shutil
import sys
from pathlib import Path

from prepare import directory, verified_pair

WORK = Path("/var/lib/waydroid")
COMMANDS = (
    "awk",
    "cat",
    "cp",
    "kill",
    "ln",
    "lxc-info",
    "mkdir",
    "modprobe",
    "mount",
    "mv",
    "ps",
    "sed",
)


def forbidden(*args, **kwargs):
    raise RuntimeError("unexpected Waydroid initialization step in offline mode")


def preflight(tools):
    expected = {
        "work": WORK,
        "images_path": WORK / "images",
        "rootfs": WORK / "rootfs",
        "overlay": WORK / "overlay",
        "overlay_rw": WORK / "overlay_rw",
        "overlay_work": WORK / "overlay_work",
        "lxc": WORK / "lxc",
        "host_perms": WORK / "host-permissions",
    }
    if tools.config.version != "1.6.3" or any(
        tools.config.defaults.get(key) != str(path) for key, path in expected.items()
    ):
        raise ValueError("unexpected Waydroid version or work directory")
    missing = [name for name in COMMANDS if not shutil.which(name)]
    if missing:
        raise ValueError("missing first-init commands: " + ", ".join(missing))


def verify_result(tools, args):
    cfg = tools.config.load(args)["waydroid"]
    if (
        cfg["images_path"] != str(WORK / "images")
        or cfg["system_ota"] != "None"
        or cfg["vendor_ota"] != "None"
        or cfg["arch"] != "arm64"
        or cfg["vendor_type"] != "MAINLINE"
        or not tools.actions.initializer.is_initialized(args)
        or "waydroid.updater.disabled=true"
        not in (WORK / "waydroid_base.prop").read_text().splitlines()
    ):
        raise RuntimeError("Waydroid did not complete offline initialization")
    lxc = WORK / "lxc/waydroid"
    required = {
        f"lxc.rootfs.path = {WORK}/rootfs",
        "lxc.arch = aarch64",
        f"lxc.include = {lxc}/config_nodes",
        f"lxc.include = {lxc}/config_session",
        f"lxc.seccomp.profile = {lxc}/waydroid.seccomp",
        "lxc.init.cmd = /init",
    }
    if (
        not required.issubset((lxc / "config").read_text().splitlines())
        or not (lxc / "waydroid.seccomp").stat().st_size
        or not (lxc / "config_session").is_file()
    ):
        raise RuntimeError("incomplete LXC configuration")
    nodes = (lxc / "config_nodes").read_text().splitlines()
    for name in ("binder", "vndbinder", "hwbinder"):
        driver = getattr(args, name.upper() + "_DRIVER")
        prefix = f"lxc.mount.entry = /dev/{driver} dev/{name} "
        if cfg[name] != driver or not any(line.startswith(prefix) for line in nodes):
            raise RuntimeError("incomplete LXC Binder mapping")


def publish(fd):
    # Waydroid considers itself initialized as soon as waydroid.cfg and
    # rootfs exist. Publish that marker last, atomically and without replacement.
    rename = ctypes.CDLL(None, use_errno=True).renameat2
    rename.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
    rename_noreplace = 1
    if rename(fd, b".offline-init/pending.cfg", fd, b"waydroid.cfg", rename_noreplace):
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error))


def first_init(tools):
    preflight(tools)
    images = WORK / "images"
    directory(WORK, private=True)
    fd = os.open(WORK, os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if os.listdir(fd) != ["images"]:
            raise ValueError("expected a freshly staged images directory only")
        with verified_pair(images, staged=True):
            pass
        if os.listdir(fd) != ["images"]:
            raise ValueError("work directory changed during verification")

        # Waydroid 1.6.3 uses this list in setup_config, init and make_base_props.
        # Confine the change to this command. Never fall through to OTA, delete
        # an overlay or initialize an existing container.
        tools.config.defaults["preinstalled_images_paths"] = [str(images)]
        tools.config.load_channels = forbidden
        tools.helpers.images.get = forbidden
        tools.helpers.images.remove_overlay = lambda args: None
        args = argparse.Namespace(
            force=False,
            images_path=None,
            details_to_stdout=True,
            verbose=False,
            quiet=False,
            action="init",
        )
        tools.prep_args(args)
        if (
            tools.helpers.arch.host() != "arm64"
            or tools.actions.initializer.get_vendor_type(args) != "MAINLINE"
        ):
            raise ValueError("expected arm64 with the MAINLINE vendor image")
        scratch = WORK / ".offline-init"
        scratch.mkdir(mode=0o700)
        args.config = str(scratch / "pending.cfg")
        args.log = str(scratch / "waydroid.log")
        tools.helpers.logging.init(args)
        logger = logging.getLogger()
        handler = logging.FileHandler(args.log, mode="x")
        logger.addHandler(handler)
        try:
            tools.actions.initializer.init(args)
            verify_result(tools, args)
        except Exception:
            logger.exception("offline initialization failed")
            raise
        finally:
            logger.removeHandler(handler)
            handler.close()
        # Match the upstream work-directory permissions for the unprivileged
        # desktop session. The images subdirectory remains private.
        os.fchmod(fd, 0o755)
        try:
            publish(fd)
        except OSError:
            os.fchmod(fd, 0o700)
            raise
    finally:
        os.close(fd)


if __name__ == "__main__":
    if len(sys.argv) != 1 or os.geteuid() != 0:
        sys.exit("run the offline first initializer as root, without arguments")
    import tools

    os.umask(0o022)
    first_init(tools)

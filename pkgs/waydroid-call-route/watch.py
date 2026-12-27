"""Invalidate snapshots from pw-dump's initial array and event batches."""
import json
import subprocess
from threading import Thread

import router


def node_state(info):
    """Keep only route facts, never device names or stream titles."""
    p = info["props"]
    name = p.get("node.name", "")
    if str(p.get("application.process.host")).lower() == "waydroid":
        role = (p.get("media.name") == "ALSA Playback", p.get("media.name") == "ALSA Capture",
                p.get("stream.monitor"), any(p.get(k) is not None for k in router.TARGETS))
    elif name.startswith(("bluez_input.", "bluez_output.")):
        role = (name.startswith("bluez_input."), p.get("device.id"), p.get("bluez5.loopback"),
                bool(p.get("api.bluez5.address")))
    elif name in (router.SPEAKER, router.MIC):
        role = name == router.SPEAKER
    else:
        return None
    return info.get("state"), p.get("object.serial"), p.get("media.class"), role


def update(tracked, batch):
    changed = False
    for item in batch:
        ident = item["id"]
        kind = item.get("type")
        value = None
        if kind == "PipeWire:Interface:Node":
            value = node_state(item["info"])
        elif kind == "PipeWire:Interface:Link":
            info = item["info"]
            value = (kind, info["state"], info["output-node-id"], info["input-node-id"])
        elif kind == "PipeWire:Interface:Metadata" and item["props"].get("metadata.name") == "default":
            # Incremental updates can remove an existing target or guard.
            changed = True
            value = kind
        if tracked.get(ident) != value:
            changed = True
            if value is None:
                tracked.pop(ident, None)
            else:
                tracked[ident] = value
    return changed


def changes(stream):
    # Each pw-dump -mN batch ends at an unindented closing bracket.
    # Ignore clients including untyped removals of our own snapshot reads.
    tracked = {}
    batch = bytearray()
    for line in stream:
        batch.extend(line)
        if line.startswith(b"]") or (line.startswith(b"[") and line.rstrip().endswith(b"]")):
            changed = update(tracked, json.loads(batch))
            batch.clear()
            if changed:
                yield None
    if batch.strip():
        raise ValueError("Incomplete PipeWire event")


def start(notify):
    process = subprocess.Popen(["stdbuf", "-oL", "pw-dump", "-mN"],
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def observe():
        try:
            with process.stdout:
                for _ in changes(process.stdout):
                    notify(process, True)
        except (OSError, ValueError, TypeError, KeyError, AttributeError):
            pass
        finally:
            process.kill()
            process.wait()
            notify(process, False)

    Thread(target=observe, daemon=True).start()
    return process

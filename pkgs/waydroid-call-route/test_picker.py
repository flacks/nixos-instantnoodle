"""Exercise real GTK controls against the private graph set up by test.sh."""
from contextlib import contextmanager
import os
import subprocess
import sys
import time


@contextmanager
def guest(direction, media, name, **kwargs):
    props = ('{ application.process.host = "waydroid" media.name = "ALSA ' + media
             + '" node.name = "' + name + '" }')
    with subprocess.Popen(["pw-cat", *direction, "--raw", "-P", props, "-"], **kwargs) as client:
        try:
            yield
        finally:
            client.terminate()


def exercise(app, audio):
    """Wait for each visible state, without clicking Refresh to advance it."""
    def showing(choice, available=("speaker", "headset", "stereo")):
        active = [name for name, (_, check) in app.rows.items() if check.get_visible()]
        sensitive = {name for name, (row, _) in app.rows.items() if row.get_sensitive()}
        return (not app.busy and active == ([choice] if choice else [])
                and sensitive == set(available) and app.refresh.get_sensitive())

    def ended():
        return (showing(None, ()) and app.session is None
                and app.status.get_label() == "Waiting for an Android call.")

    def add_sink(profile):
        subprocess.run(["pw-cli", "create-node", "adapter",
                        f"{{ factory.name=support.null-audio-sink node.name=bluez_output.mock.{profile} "
                        "media.class=Audio/Sink object.linger=true audio.position=[ FL FR ] "
                        "priority.session=150 api.bluez5.address=mock device.id=88 }"], check=True)

    yield lambda: showing("stereo")
    old = app.session
    for key in ("speaker", "stereo", "headset", "stereo"):
        # Supersede a background read. A late callback and a burst of
        # events must not interrupt the requested switch or submit it again.
        app.select(background=True)
        stale = app.request
        app.rows[key][0].emit("activated")
        app.show_result(stale, None, "Obsolete", False, None)
        app.changed(app.monitor, True)
        assert app.busy and app.status.get_label() == "Switching audio…"
        yield lambda: showing(key)
        print("verified", key, flush=True)

    def unexpected_write(*_):
        writes.append(True)
        raise AssertionError("Unrequested route write")

    writes = []
    # Remove the target after the tap and final serial check but before
    # the policy sees the request. Until lookup succeeds, no identity is
    # known, so even a matching device must wait for another explicit tap.
    app.rows["speaker"][0].emit("activated")
    yield lambda: showing("speaker")
    write = audio.write
    sink = audio.read_graph().device("bluetooth")

    def lost(stream, request):
        writes.append(stream)
        subprocess.run(["pw-cli", "destroy", str(sink)], check=True)
        write(stream, request)

    audio.write = lost
    app.rows["headset"][0].emit("activated")
    yield lambda: showing(None, ("speaker",))
    assert writes == [old[0][0]] and not audio.read_graph().peers(0)
    add_sink("retry")
    yield lambda: showing(None)
    assert not audio.read_graph().peers(0)
    audio.write = write
    app.rows["stereo"][0].emit("activated")
    yield lambda: showing("stereo")
    print("verified guard before initial lookup and explicit retry", flush=True)

    writes.clear()
    audio.write = unexpected_write
    sink = audio.read_graph().device("bluetooth")
    subprocess.run(["pw-cli", "destroy", str(sink)], check=True)
    yield lambda: showing(None, ("speaker",)) and app.status.get_label() == "Route unavailable"
    add_sink("2")
    yield lambda: showing("stereo")
    print("verified guarded device loss and return", flush=True)

    # Calls can end before PipeWire tears down the streams, or the guest
    # can enter communication mode after the two streams become visible.
    audio.communication = lambda: False
    yield ended
    audio.communication = lambda: True
    yield lambda: showing("stereo")
    print("verified mode changes with an unchanged pair", flush=True)

    # Reproduce the Signal hangup order: capture closes, playback lingers.
    # Verify no idle guest queries while waiting for the next call.
    subprocess.run(["pw-cli", "destroy", str(old[1][0])], check=True)
    yield ended
    subprocess.run(["pw-cli", "destroy", str(old[0][0])], check=True)
    guest_reads = []
    audio.communication = lambda: guest_reads.append(True) or True
    app.changed(app.monitor, True)
    timer = app.timer
    app.changed(app.monitor, True)
    assert timer and app.timer == timer
    yield lambda: not app.dirty and not app.request
    assert ended() and app.timer is None and not guest_reads
    # Only test.sh's isolated null devices are present. Simulate a second
    # call without copying the first call's metadata or picking a route.
    with (open("/dev/zero", "rb") as silence,
          guest(["-p"], "Playback", "guest-stream", stdin=silence),
          guest(["-r", "--channels", "1"], "Capture", "guest-input", stdout=subprocess.DEVNULL)):
        yield lambda: showing("stereo")
        assert all(a != b for a, b in zip(app.session, old))
        assert guest_reads and not writes
        print("verified hangup and fresh call without a route write", flush=True)
        previous = app.monitor
        previous.kill()
        yield lambda: showing(None, ()) and "Live updates stopped" in app.status.get_label()
        app.refresh.emit("clicked")
        yield lambda: showing("stereo")
        app.changed(previous, False)
        assert showing("stereo") and not writes
        print("verified monitor disconnect and manual reconnect", flush=True)


def main():
    import router
    import test_pair
    from picker import GLib, Picker

    assert os.environ["PIPEWIRE_RUNTIME_DIR"] == os.environ["HOME"] == os.environ["XDG_RUNTIME_DIR"]
    session = router.read_graph()
    assert session.nodes[session.session[0][0]]["node.name"] == "guest-stream"
    assert session.nodes[session.session[1][0]]["node.name"] == "guest-input"
    assert session.nodes[session.device("bluetooth")]["api.bluez5.address"] == "mock"
    assert session.nodes[session.device("headset")]["node.name"] == "bluez_input.mock"
    # Only this test process substitutes an Android in-call event.
    from types import SimpleNamespace
    import picker
    picker.router = SimpleNamespace(communication=lambda: True, apply=router.apply,
        read_graph=test_pair.read_virtual, write=router.write, RouteError=router.RouteError)
    app = Picker()
    finished = False
    if sys.argv[1:] == ["--auto"]:
        steps = exercise(app, picker.router)
        check = lambda: True
        deadline = time.monotonic() + 10

        def run_step():
            nonlocal check, deadline, finished
            try:
                if check():
                    check = next(steps)
                    deadline = time.monotonic() + 10
                elif time.monotonic() >= deadline:
                    raise AssertionError("Timed out waiting for picker state")
                return True
            except StopIteration:
                finished = True
            except Exception:
                import traceback
                traceback.print_exc()
            steps.close()
            app.get_active_window().close()
            return False

        GLib.timeout_add(100, run_step)
    else:
        def report(*_):
            if not app.busy:
                state = test_pair.read_virtual().active()
                if state != getattr(app, "last", None):
                    print("selection", state, flush=True)
                    app.last = state
        app.connect_after("activate", lambda *_: GLib.timeout_add(500, lambda: (report(), True)[1]))
    result = app.run([sys.argv[0]])
    assert not app.monitor and not app.timer and not app.request
    return result or int(sys.argv[1:] == ["--auto"] and not finished)


if __name__ == "__main__":
    sys.exit(main())

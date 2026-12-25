"""Exercise real GTK controls against the private graph set up by test.sh."""
import sys


def main():
    import router
    import test_pair
    from picker import GLib, Picker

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
    expected = iter(("stereo", "speaker", "stereo", "headset", "stereo", None))
    finished = False

    def run_step():
        nonlocal finished
        if app.busy:
            return True
        active = [name for name, (_, check) in app.rows.items() if check.get_visible()]
        if not app.session:
            if active or any(row.get_sensitive() for row, _ in app.rows.values()):
                print("Unexpected active controls", flush=True)
            else:
                finished = True
            app.quit()
            return False
        step = next(expected)
        if active != [step]:
            print("Unexpected selection", flush=True)
            app.quit()
            return False
        print("verified", step, flush=True)
        if step == "stereo":
            if not hasattr(app, "next_key"):
                app.next_key = "speaker"
            elif app.next_key == "speaker":
                app.next_key = "headset"
            else:
                picker.router.communication = lambda: False
                app.refresh.emit("clicked")
                return True
            key = app.next_key
        else:
            key = "stereo"
        app.rows[key][0].emit("activated")
        return True

    if sys.argv[1:] == ["--auto"]:
        GLib.timeout_add(450, run_step)
    else:
        def report(*_):
            if not app.busy:
                state = test_pair.read_virtual().active()
                if state != getattr(app, "last", None):
                    print("selection", state, flush=True)
                    app.last = state
        app.connect_after("activate", lambda *_: GLib.timeout_add(500, lambda: (report(), True)[1]))
    result = app.run([sys.argv[0]])
    return result or int(sys.argv[1:] == ["--auto"] and not finished)


if __name__ == "__main__":
    sys.exit(main())

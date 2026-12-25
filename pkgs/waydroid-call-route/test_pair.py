"""Run the actual controller inside test.sh's isolated graph."""
import router


def read_virtual():
    graph = router.read_graph()
    for node in graph.nodes.values():
        if node.get("node.name") == "bluez_input.mock.0" and node.get("media.class") == "Audio/Source/Virtual":
            node["media.class"] = "Audio/Source/Internal"
    return graph


def select_all():
    pair = read_virtual().session
    for choice in ("speaker", "stereo", "headset", "stereo"):
        assert router.apply(choice, pair, read_virtual, router.write, lambda: True) == choice
        print("confirmed", choice, flush=True)


if __name__ == "__main__":
    select_all()

"""Run the actual System UI callbacks against a shared overlay manager on a host JDK."""

import subprocess
import sys
from pathlib import Path


def method(source, signature):
    start = source.index(signature)
    depth = 0
    for index in range(source.index("{", start), len(source)):
        depth += (source[index] == "{") - (source[index] == "}")
        if depth == 0:
            return source[start : index + 1]
    raise ValueError(signature)


def main():
    view, tuner, sdk = (Path(path).read_text() for path in sys.argv[1:])
    # Exercise the callback window between construction and attachment.
    constructor = method(view, "public NavigationBarInflaterView(")
    attach = method(view, "protected void onAttachedToWindow(")
    assert "NavigationModeController.class).addListener(this)" in constructor
    assert "private boolean mIsHintEnabled;" in view
    assert "addTunable(this, KEY_NAVIGATION_HINT)" in attach
    assert "import lineageos.providers.LineageSettings;" in view
    methods = [
        method(view, "public void onNavigationModeChanged(int mode)"),
        method(view, "public void onTuningChanged(String key, String newValue)"),
        method(view, "private void updateHint()"),
    ]
    parser = method(tuner, "public static boolean parseIntegerSwitch(")
    system = sdk.split("public static final class System extends", 1)[1]
    getter = method(
        system,
        "public static int getIntForUser(ContentResolver cr, String name, int def, int userId)",
    )
    template = Path(__file__).with_name("Harness.java.in").read_text()
    harness = template.replace("/* METHODS */", "\n".join(methods))
    harness = harness.replace("/* TUNER */", parser).replace("/* GETTER */", getter)
    Path("Harness.java").write_text(harness)
    subprocess.run(["javac", "Harness.java"], check=True)
    return subprocess.run(["java", "-ea", "-cp", ".", "Harness"]).returncode


if __name__ == "__main__":
    sys.exit(main())

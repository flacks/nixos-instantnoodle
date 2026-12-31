"""Splice pinned System UI methods into the host fixture, unchanged."""
from pathlib import Path
import sys

def method(source, declaration):
    text = Path(source + ".java").read_text()
    assert text.count("    " + declaration + "(") == 1
    start = text.index("    " + declaration + "(")
    end = text.index("\n    }\n", start)
    return text[start:end + 6]

controller = method("NavigationBarController", "public void onConfigChanged")
handler = "\n".join(method("EdgeBackGestureHandler", name) for name in (
    "public void onConfigurationChanged",
    "private void updateDisplaySize",
    "private boolean isWithinInsets",
    "private boolean isWithinTouchRegion",
))
print(Path(sys.argv[1]).read_text()
      .replace("// CONTROLLER", controller)
      .replace("// HANDLER", handler))

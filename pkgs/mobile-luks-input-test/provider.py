"""A non-secret unlock-command fixture; no host device mapping is created."""
import json
from pathlib import Path
import sys

mode, receipt, source, mapper, *flags = sys.argv[1:]
Path(receipt).write_text(json.dumps(dict(source=source, mapper=mapper, flags=flags)))
raise SystemExit(1 if mode.startswith('failure-') else 0)

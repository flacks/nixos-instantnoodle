import hashlib
import json
import os
from pathlib import Path
import signal
import sys

mode = sys.argv[1]
if mode == 'exit':
    sys.exit(9)
if mode == 'signal':
    os.kill(os.getpid(), signal.SIGTERM)
data = sys.stdin.buffer.read()
stdin_link = os.readlink('/proc/self/fd/0')
duplicates = []
for fd in Path('/proc/self/fd').iterdir():
    try:
        if int(fd.name) > 2 and os.readlink(fd) == stdin_link:
            duplicates.append(fd.name)
    except FileNotFoundError:
        pass
print('CAPTURE ' + json.dumps(dict(size=len(data), sha256=hashlib.sha256(data).hexdigest(),
    extra_stdin_fds=duplicates, arguments=sys.argv[2:])))

"""Pass Slate's resolved plugin artifacts to the native test environment."""

import os
import subprocess
import sys

program, *arguments = sys.argv[1:]
separator = arguments.index("--")
keys = arguments[:separator:2]
values = arguments[1:separator:2]
environment = os.environ | dict(zip(keys, values, strict=True))
sys.exit(subprocess.run([program, *arguments[separator + 1:]], env=environment).returncode)

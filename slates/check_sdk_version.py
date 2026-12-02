"""Validate the version declared by the selected legacy Salts SDK release."""

import re
import sys
from pathlib import Path

metadata, expected, stamp = sys.argv[1:]
version = re.search(r'^set\(PACKAGE_VERSION "([^"]+)"\)', Path(metadata).read_text(encoding="utf-8"), re.M)
if not version or version[1] != expected:
    sys.exit(f"{metadata}: expected {expected}, found {version[1] if version else 'no package version'}")
if Path(metadata).name == "SaltsCNetConfigVersion.cmake" and tuple(map(int, expected.split("."))) < (0, 1, 14):
    sys.exit("MySQL authentication requires SaltsCNet 0.1.14 or newer")
Path(stamp).write_text(expected + "\n", encoding="ascii")

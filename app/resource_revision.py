"""Make a changed PE resource invalidate the final Studio and menu-test links."""

import hashlib
from pathlib import Path
import sys

resource, output = map(Path, sys.argv[1:])
digest = hashlib.sha256(resource.read_bytes()).hexdigest()
output.write_text(f"typedef char turbodb_studio_resource_revision_{digest}[1];\n", encoding="ascii")

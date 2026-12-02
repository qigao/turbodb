"""Check only the direct dynamic imports of the generic ORM library."""

import re
import subprocess
import sys

inspector, option, library = sys.argv[1:]
patterns = {
    "-p": r"DLL Name:\s*(\S+)",
    "/DEPENDENTS": r"^\s+([^\s]+\.dll)\s*$",
    "-d": r"\(NEEDED\).*?\[([^\]]+)\]",
}
output = subprocess.check_output([inspector, option, library], text=True)
imports = re.findall(patterns[option], output, flags=re.IGNORECASE | re.MULTILINE)
if not imports:
    sys.exit(f"No dynamic dependencies found for {library}")
for name in imports:
    if re.search(r"sqlite|libpq|postgres|tidesdb|tedis|libmysql|mariadb|mongoc|bson", name, re.I):
        sys.exit(f"Generic ORM imports a database client: {name}")

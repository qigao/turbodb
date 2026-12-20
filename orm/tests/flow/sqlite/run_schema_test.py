"""Run the SQLite model suite against a fresh database bootstrapped by dbtools."""

from contextlib import contextmanager
import os
from pathlib import Path
import subprocess
import sys
import tempfile


@contextmanager
def schema_environment(plugin, dbtools, ddl):
    with tempfile.TemporaryDirectory() as directory:
        database = str(Path(directory) / "schema.db")
        result = subprocess.run([dbtools, "--driver", "sqlite", "schema", "apply",
                                 "--plugin", plugin, "--database", database, "--file", ddl])
        if result.returncode:
            sys.exit(result.returncode)
        yield os.environ | {"ORM_SQLITE_PLUGIN": plugin, "ORM_SCHEMA_DB": database}


if __name__ == "__main__":
    program, driver, tools, schema, *arguments = sys.argv[1:]
    with schema_environment(driver, tools, schema) as environment:
        sys.exit(subprocess.run([program, *arguments], env=environment).returncode)

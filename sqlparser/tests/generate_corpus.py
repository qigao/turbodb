"""Generate the fixture table and report paths for the native corpus tests."""

import argparse
import json
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("dialect", choices=["sqlite", "mysql"])
parser.add_argument("root", type=Path)
parser.add_argument("output", type=Path)
args = parser.parse_args()
root = args.root.resolve()
reports = args.output.resolve().parent

if args.dialect == "sqlite":
    paths = sorted(file.relative_to(root).as_posix() for file in root.rglob("*.sql"))
    entries = [json.dumps(path) for path in paths]
    definitions = {
        "SQLPARSER_CORPUS_ROOT": root.as_posix(),
        "SQLPARSER_CORPUS_REPORT": (reports / "corpus-results.tsv").as_posix(),
        "SQLPARSER_SQLITE_CORPUS_REPORT": (reports / "corpus-sqlite-results.tsv").as_posix(),
    }
    table = "static const char *const corpus_files[]"
else:
    fields = ("file", "source", "mysql_expectation", "mysql_error", "sql_mode",
              "parser_expectation", "gap", "first_line", "last_line", "offset", "length")
    cases = json.loads((root / "manifest.json").read_text(encoding="utf-8"))["cases"]
    entries = ["{" + ", ".join(json.dumps(case[key]) for key in fields) + "}" for case in cases]
    definitions = {
        "SQLPARSER_MYSQL_CORPUS_ROOT": root.as_posix() + "/",
        "SQLPARSER_MYSQL_CORPUS_REPORT": (reports / "mysql-spec-results.tsv").as_posix(),
    }
    table = "static const struct mysql_fixture fixtures[]"

if not entries:
    parser.error(f"No {args.dialect} fixtures in {root}")
lines = [f"#define {key} {json.dumps(value)}" for key, value in definitions.items()]
lines += [table + " = {", *("  " + entry + "," for entry in entries), "};"]
header = ("\n".join(lines) + "\n").encode()
if not args.output.exists() or args.output.read_bytes() != header:
    args.output.write_bytes(header)

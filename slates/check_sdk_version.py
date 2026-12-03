"""Validate the version in a verified Salts SDK restore receipt."""

import argparse
import json
import sys
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("metadata", type=Path)
parser.add_argument("expected")
parser.add_argument("stamp", type=Path)
parser.add_argument("--minimum")
args = parser.parse_args()

version = json.loads(args.metadata.read_text(encoding="utf-8"))["version"]
if version != args.expected:
    sys.exit(f"{args.metadata}: expected {args.expected}, found {version}")
if args.minimum and tuple(map(int, version.split("."))) < tuple(map(int, args.minimum.split("."))):
    sys.exit(f"{args.metadata}: requires {args.minimum} or newer, found {version}")
args.stamp.write_text(version + "\n", encoding="ascii")

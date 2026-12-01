"""Convert Slate's completed test results to the CI JUnit artifact."""

import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

log, destination = map(Path, sys.argv[1:])
suite = ET.Element("testsuite", name="TurboDB")
case = None
for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
    start = re.fullmatch(r"RUN  (\S+)", line)
    if start:
        case = ET.SubElement(suite, "testcase", name=start[1])
    elif case is not None:
        name = case.get("name")
        if line == f"PASS {name}":
            case = None
        elif line.startswith(f"FAIL {name} "):
            ET.SubElement(case, "failure", message=line)
            case = None

if case is not None:
    ET.SubElement(case, "error", message="Test ended without a result")
if not len(suite):
    case = ET.SubElement(suite, "testcase", name="Slate test runner")
    ET.SubElement(case, "error", message="No tests started. See tests.log.")
suite.set("tests", str(len(suite)))
suite.set("failures", str(len(suite.findall("testcase/failure"))))
suite.set("errors", str(len(suite.findall("testcase/error"))))
ET.indent(suite)
ET.ElementTree(suite).write(destination, encoding="utf-8", xml_declaration=True)

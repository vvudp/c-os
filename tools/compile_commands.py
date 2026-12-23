"""Combine Clang -MJ fragments into the workspace compilation database."""

import json
from pathlib import Path
import sys


def main():
    output, *fragments = map(Path, sys.argv[1:])
    commands = [json.loads(path.read_text().strip().removesuffix(",")) for path in fragments]
    temporary = output.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(commands, indent=2) + "\n")
    temporary.replace(output)


if __name__ == "__main__":
    main()

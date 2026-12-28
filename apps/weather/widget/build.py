#!/usr/bin/env python3
"""Package the standalone Nokia Web Runtime weather widget."""

import sys
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile


widget = Path(__file__).resolve().parent
output = Path(sys.argv[1])
output.parent.mkdir(parents=True, exist_ok=True)
with ZipFile(output, "w", ZIP_DEFLATED) as package:
    for name in ("Info.plist", "index.htm", "tile.js", "Icon.png"):
        package.write(widget / name, "WeatherTile/" + name)

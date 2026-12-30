#!/bin/sh
# Compiles the firmware for this computer and runs every check. Needs g++ and Python 3.
# The dashboard checks also need Playwright with Chromium (pip install playwright, then
# playwright install chromium); without it they are skipped.
set -e
cd "$(dirname "$0")"
B="${BUILD_DIR:-$(mktemp -d)}"
cp ../ColdChainLogger.ino "$B/firmware.inc"
# The Arduino IDE adds a declaration of every function. This does the same.
python3 - "$B" <<'PY'
import re, sys
text = open(sys.argv[1] + '/firmware.inc').read()
text = text[:text.index('const char INDEX_HTML[] PROGMEM')]
found = re.findall(r'^((?:void|bool|int|uint32_t|File|const char\*) \w+\([^;{]*\)) \{', text, re.M)
open(sys.argv[1] + '/prototypes.h', 'w').write('#include "Arduino.h"\n' + ''.join(f + ';\n' for f in found))
PY
g++ -std=gnu++17 -O1 -g -Wall -fsanitize=address,undefined -Imock -I"$B" -I. test_firmware.cpp -o "$B/test_firmware"
"$B/test_firmware" ../simulated_24h_log.csv
g++ -std=gnu++17 -O1 -Wno-format-truncation -Imock -I"$B" -I. simulator_server.cpp -o "$B/simulator_server"
if python3 -c "import playwright" 2>/dev/null; then
  python3 test_dashboard.py "$B/simulator_server"
else
  echo "Dashboard checks skipped: Playwright is not installed."
fi

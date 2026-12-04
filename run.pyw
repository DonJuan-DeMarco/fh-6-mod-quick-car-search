# Double-click on Windows to start without a console window.
# Add --window for the stand-alone search window, --demo to try the overlay without the game.
import sys

from quicksearch.__main__ import run

raise SystemExit(run(sys.argv[1:]))

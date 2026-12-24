"""What RA-WiiFi.exe starts (build_exe.py)."""
import sys

import wiira

sys.exit(wiira.main(sys.argv[1:]))

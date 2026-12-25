#!/usr/bin/env python3
"""Guard where main() takes and gives back the lock on the saves folder.

program_set_lock_test proves the lock. This proves its place in main(): before
the first save file is read, for every title, and let go before a restart.
"""

import re
from pathlib import Path

MAIN = (Path(__file__).resolve().parents[1] / "src" / "main.cpp").read_text(encoding="utf-8")

LOCK = "const int lock_result=psx_program_set_lock_wait(memcard_dir_str.c_str(), 5000);"
at = MAIN.index(LOCK)
taken = MAIN[at:][:1800]

# Only a run that writes no card goes without the lock.
assert "if (PSX_BOARD_EXTERNAL || memcard1_enabled || slot2_on) {" in MAIN[at - 400:at]
# Another copy is always refused. A folder that cannot be locked refuses only
# the programs of a set.
assert re.search(r'if \(lock_result < 0 && !g_program_discs\.empty\(\)\)\s*'
                 r'return refuse_start\("program_set_lock"', taken)
assert "if (lock_result == 0) {" in taken
assert 'return refuse_start("already_running"' in taken

assert at < MAIN.index("memcard_init_slots(memcard_dir_str.c_str(), slots);")
assert at < MAIN.index("psx_board_bind_save_directory(")

# A process that starts itself again lets go first, or the new one could be
# refused while the old one is still ending.
restarts = re.findall(r"(.*\n.*)\n *(?:psx_relaunch_self_with|psx_android_request_restart)\(", MAIN)
assert len(restarts) == 3
assert all("psx_program_set_lock_release();" in before for before in restarts)

print("saves lock wiring: ok")

"""Write a C++ test with functions of main.cpp in it.

A line `// main.cpp: <signature>` in the test becomes that function, taken from
the source as it is. The test links like any other target, so it can use the
build's SDL. Usage: expand_main_cuts.py main.cpp test.cpp output.cpp
"""
import sys
from pathlib import Path
from test_netplay_load_apply_flow import function_body

main_path, test_path, out_path = map(Path, sys.argv[1:4])
main = main_path.read_text(encoding='utf-8')
MARK = '// main.cpp: '
out = [f'#line 1 "{test_path.as_posix()}"']
for number, line in enumerate(test_path.read_text(encoding='utf-8').splitlines(), 1):
    if not line.startswith(MARK):
        out.append(line)
        continue
    head = line[len(MARK):].strip() + ' {'
    at = main.count('\n', 0, main.index(head)) + 1
    out += [f'#line {at} "{main_path.as_posix()}"', head + function_body(main, head) + '}',
            f'#line {number + 1} "{test_path.as_posix()}"']
out_path.write_text('\n'.join(out) + '\n', encoding='utf-8')

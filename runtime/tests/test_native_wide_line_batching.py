#!/usr/bin/env python3
"""Pin native-wide line batching in the OpenGL backend (source-only).

With native-wide on, every immediate line used to flush the textured batch
and rebind the hr and wide surfaces for its mirror. R4 draws hundreds of
lines per race frame, which held its 21:9 race at 1x to about 53 frames/s.
A line is a quad of the flat batch at every scale (gpu_line). The batch is
drawn and mirrored under the state it meets when it is flushed, so it is
drained before that state changes: GP0(E6) check changes, a full-screen flat
rect's mirror suppression, wide reconfiguration, and switching or disabling
the native-wide target.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
GL = (ROOT / "runtime/src/gpu_gl_renderer.c").read_text(encoding="utf-8")


def definition(text, name):
    m = re.search(r"^static [\w ]+\b" + name + r"\([^;{]*\)\s*\{", text, re.M)
    assert m, "no definition of " + name
    depth, i = 0, m.end() - 1
    while True:
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[m.start():i + 1]
        i += 1


line = definition(GL, "gpu_line")
assert "flat_batch_room(6, semi, 0, 0, 0)" in line and "glDrawArrays" not in line, (
    "a line is queued with the flat triangles, never drawn on its own")
assert "GL_LINES" not in GL, "OpenGL's own lines leave out the last pixel"

DRAIN = re.compile(r"\bflush_flat_batch\(\);")


def drained_before(body, then, why, last=False):
    m = DRAIN.search(body)
    assert m and then in body, why
    assert m.start() < (body.rindex(then) if last else body.index(then)), why


for name in ("glb_wide_set_target", "glb_wide_disable_target"):
    # last: glb_wide_set_target clears g_wide_cur early when GL is down.
    drained_before(definition(GL, name), "g_wide_cur =",
                   name + " must drain queued lines into the old target first",
                   last=True)
drained_before(definition(GL, "glb_wide_configure"), "wide_free_all();",
               "wide reconfiguration drains queued lines before the surfaces change")
mask = definition(GL, "glb_set_mask_bits")
assert re.search(r"if \(next_check != s_mask_check\)\s*(?:\{[^}]*?)?"
                 r"\bflush_flat_batch\(\);", mask), (
    "a mask-check change drains queued lines")
drained_before(mask, "rebuild_mask_stencils();",
               "queued lines set their mask bits before the stencil is rebuilt")
drained_before(mask, "s_mask_check = next_check;",
               "queued lines draw under the check state they were issued with")
rect = definition(GL, "gpu_flat_rect")
drained_before(rect, "s_wide_suppress = 1;",
               "a full-screen rect's mirror suppression must not reach queued lines")

print("native-wide line batching guards passed")
sys.exit(0)

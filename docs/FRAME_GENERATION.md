# Geometry interpolation replacement (in progress)

The legacy temporal crossfade, duplicate-frame smoother, inferred draw-list
interpolation, reprojection and guest draw replay paths are retired. Their
configuration keys cannot activate them. Rejection-only ABI adapters remain
while consumers migrate. The GL history, replay-image queue, temporal selector,
cost planner and output scheduler have been removed. Stereo and netplay own-view
VRAM transactions retain their separate backup, journal and restoration paths.
Historical investigations remain in Git history.

The replacement owns explicit scene snapshots and immutable texture versions.
Object identity, lifetime, topology, local vertices, transforms and camera domains
come from title source metadata. It never infers correspondence from screen
positions, depth, draw order or nearby coordinates. Arithmetic, untracked writes
and reset invalidate transported source tokens. Camera cuts, invalid metadata,
resource limits and unsupported command streams select the native fallback.

`presentation_scene.c` samples decomposed object and camera poses, shortest-arc
quaternion rotation and corresponding animated vertices. `presentation_draw.c`
clips before perspective division and preserves command/resource order.
`presentation_gpu.inc` renders into a separate GL target at the actual internal
resolution; retained native-word texture versions cannot be overwritten while
referenced. Source capture and rendering never execute guest code or modify
CPU, RAM or authoritative VRAM. Export readback is separate from live rendering.

The Ape development adapter captures skeletal, rigid, world, terrain and explicit
subdivision sources. Ordered asynchronous GPU snapshots prepare the midpoint
between adjacent complete scenes. The ordinary repeated-buffer presentation can
select that output after a nonblocking completion check. A missing or late pair
keeps the native presentation deadline. This supplies the fixed 60 FPS pilot.
Vulkan can also present the fixed midpoint using private color and depth-stencil
attachments and ordered copies of raw VRAM for its retained textures. The
ordinary Vulkan present selects an intermediate only when its fence is ready
and the display region repeats.

The opt-in display-rate pilot (`PSX_GEOMETRY_DISPLAY_RATE=1`) requires OpenGL
with the render and present threads active and a title with a scene provider.
After a qualified midpoint present, the render worker uses the active display
interval to schedule additional samples of the same pair. It gives pending
native records priority, estimates preparation cost, and reserves present
queue space for the next native frame. A late output or an unavailable slot
expires. At 120 and 144 Hz the current Ape producer has one eligible extra
slot per scene pair. The debug render-thread report counts eligible spans
and submitted extra frames separately.

Full-rate titles draw a new image every VBlank, so no native buffer repeats
and no midpoint present ever arms the extras. Such a title calls
`psx_presentation_gpu_set_native_display_rate(1)` with its prepare callback:
the ordinary native VRAM present then arms the same display-rate slots, the
native image itself stays exactly as drawn, and only the in-between slots are
prepared (crop = the native display rectangle; the title maps the slot alpha,
0.5..1, onto its own pair). A registered prepare callback also publishes the
display-rate timing without `PSX_GEOMETRY_DISPLAY_RATE`. Native-wide presents
and post effects are not armed. TombaRecomp's geometry interpolation mod is
the first user: it pairs the displayed frame with the next frame the game has
already completed (Tomba shows each ordering table one flip after drawing it),
so no source-frame latency is added.

Scheduling (`presentation_display_tick`): queued native records do not hold
back an in-between. It is built as soon as its slot is armed, so its GPU work
is queued ahead of the next native frame's, and a built image is presented at
its target time even with records pending (it is a quad and a present-thread
hand-off). The build estimate is a moving average, not the last spike, and a
build is attempted whenever it fits before the slot's expiry (target + a
quarter interval); a late image is presented before expiry. The tick does not
poll the image's GPU fence before handing it over: it is drawn and composed in
the render thread's context, and the present thread GPU-waits the composed
frame's fence before swapping. Without these, a
title whose emulation keeps the ring busy all frame (Tomba's top-down maps
upload their background every frame) lost a third of its in-betweens, one
slow build cancelled the next several slots, and in-betweens queued behind
native work were still on the GPU when their slot expired. A built image is
composed and handed over at once with its target time (`pt_submit_at`): the
present thread holds it until then and drops it if a newer frame queues behind
it or its slot has expired. Waiting on the render thread for the target missed
the slot's quarter-interval window whenever the next native frame's records
kept that thread busy through it (Tomba at 120 Hz: about 1 in 40 in-betweens,
each a visible 17 ms step). `{"cmd":"render_thread"}` reports the remaining
drops by cause under `display_rate_drop`, and present-thread drops as
`timed_skipped`.

Focused scene/draw, source-transport and title-producer checks cover identity,
discontinuities, clipping and state preservation. Actual-game 60 FPS checks have
qualified opening-level movement, camera turns, actual jumps and current-build
save/load at 3x, including matching Native/60 FPS guest fingerprints. A separate
3x GL fixture checks stereo restoration, native
surface preservation and full-resolution geometry PNG export. Broader scene coverage, display-rate support and
remaining consumer migration are still open. No complete replacement release
is claimed by these development checks.

Measure display-rate responsiveness against
the native baseline, targeting <=16.67 ms added median/p95 input-to-visible delay.
If complete bracketing frames cannot satisfy that budget, revisit the design
rather than introduce prediction or additional source-frame latency.

Track implementation and final qualification in central Beads issue
`beads-eio.3.445`.

## Named draw lists (`[video] smooth_motion`)

The path above needs a title that captures its models and cameras. A title whose
scene is mostly 2D packets (sprites, map cells, text over projected polygons) can
use `presentation_list.c` instead: the runtime records each picture's draw list
and draws the newer of two lists again with the primitives both have moved part
of the way. Correspondence is still never inferred. The title names it:

```c
/* after an actor, map cell or effect has written its GPU packets */
psx_mod_draw_owner_range(first, end, owner, 0);
```

`owner` is any number that stays the same for the same thing in both frames. A
primitive is paired with the one of the same owner, at the same offset in the
range, of the same GP0 kind; the k-th such use of one packet pairs with the k-th.
Call it every frame before the list is sent, for unchanged packets too. The range
may be in main RAM or in memory from `psx_mod_alloc_gpu_dma_memory()`. Flags:
`PSX_MOD_DRAW_CUT` (do not blend this owner this frame) and `PSX_MOD_DRAW_HOLD`
(fixed to the screen: menus, text). `psx_mod_draw_interpolation_config()` sets the
longest move that is blended (48 native pixels by default), how many lists make a
picture, and late submission; `psx_mod_draw_interpolation_cut()` starts over at a
map change or camera cut. Savestate loads, rewind, fast-forward, movies and
netplay need no call. `psx_mod_draw_interpolation_active()` tells a title whether
the naming is worth doing: the player has it on, with OpenGL. Ask every frame.

When the title knows the movement itself, `psx_mod_draw_owner_moved(first, end, dx,
dy)` gives it (new minus old place, 16.16 native pixels) and no partner is looked
for. The range moves as one rigid piece. That is for a figure made of several
quads whose animation changes: quad k may then be another part of the body, so
pairing it with the older quad k would be wrong.
`psx_mod_draw_owner_moved_far()` also takes how much further away the figure is now
(GTE SZ, 16.16). Give it when the figure is drawn with a depth: otherwise the pictures
in between move its place but keep its newest distance, and it can sink into the ground.

What is drawn:

- Order, texture coordinates, textures, blending and clips are the newer list's.
  Positions and vertex colours move. Sprites and unprecise polygons move by whole
  output pixels, so they stay as sharp as native ones.
- Named polygons that share a corner in both lists move it by the same amount, also
  when only one of them has an exact (PGXP) position, so no crack opens between
  them. A polygon without a partner that shares an edge with ones that move goes
  with them (`joined`): a map tile that has just come into view.
- No partner and no such neighbour, `HOLD`, `CUT`, unnamed, or moved too far: as in
  the newer list. That is not an error. What has left the newer list is not drawn.
- A named primitive that misses the picture by up to the longest move is kept for
  the in-between pictures only, so nothing opens at the edge it has just left by.
  The renderer does not get it: the native picture and VRAM stay as they were. A
  title that culls exactly at the screen edge should list one row more on every
  side while `psx_mod_draw_interpolation_active()`.
- Nothing blended at all: the native picture stays.

A picture is everything drawn into the hidden buffer between two changes of the
display start (GP1(05h)). With the usual VSync, PutDispEnv, DrawOTag loop the next
list is complete soon after the flip, so the repeats of the picture on screen
already move toward it and nothing is shown later than without the setting. A game
that sends its list just before the flip needs `PSX_MOD_DRAW_INTERPOLATION_LATE`:
each new picture is then reached a VBlank or so later.

Textures come from VRAM snapshots. When a frame uploads, copies, fills or draws
over texels it has already used, the snapshot before that change is kept, up to
three per frame. The native picture stays, with the reason counted, for: one
buffer only, drawing on the shown buffer, sampling the frame's own picture, more
VRAM changes than that, host texture banks, projected mod geometry and the
software and Vulkan renderers. A title that installs its own
presentation provider keeps it. `psx_mod_draw_interpolation_reason()` gives a
title the current reason as a word, so its menu can say why nothing changes.

A motion trail (a sprite or level quad that copies the picture on screen, tagged with
`psx_mod_tag_feedback_rect()`) goes on into the native-wide margins in these
pictures too. Its margin columns are not in VRAM, so the list keeps a copy of the
part it read, one for each side. The same goes for a tagged sprite that shows a
picture the game stored elsewhere with VRAM copies: those copies keep the margins
beside the columns they take. A tagged sprite that copies any other buffer leaves
the native picture (`unsupported_draw`).

With an HD texture pack each primitive keeps the replacement its native draw
used, or the PS1's texels where that draw had none (not in the pack, still being
decoded). Nothing is looked up or decoded again. When the renderer has dropped
one of those pictures since (`PSX_HD_GL_CACHE_MIB`, another pack), the native
picture stays and `replacement_textures` counts it.

With the PGXP depth buffer on, the list is drawn with one too: the same
triangles are tested, the buffer is cleared at the same places, seams are widened
by the same setting, and a vertex's depth moves with its position. The native
renderer draws its queued triangles together, and those are tested against the
earlier ones but not against each other; the recorder notes where each such run
ends, so an in-between picture hides the same surfaces as its neighbours.

An in-between picture has a target of its own at the internal resolution, as large
as the picture on screen (for 320x240 at 16x 150 MiB with its depth buffer). It
keeps to the same limits as the renderer's surfaces, the graphics card's largest
one and `PSX_GL_VRAM_BUDGET_MB`. Without room the native picture stays and the
reason is `too_large`.

The debug command `draw_list` reports the last pair (blended, moved, no partner, joined,
jumped, held, unnamed) and those counts, and with `"png":"path","percent":50` saves the
picture that far between the last two frames, with the window hidden too. 100
draws the newer list unmoved, which must look like the native picture.
`presentation_list_test` covers the pairing rules, `gl_draw_list_motion_test` the
pixels and that guest VRAM is the same with the setting on and off.

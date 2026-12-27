# HD texture packs

The **HD Texture Packs** mod loads compatible PNG/JPEG/WebP replacement images and can
dump original textures encountered during gameplay. It is disabled by default.
Use **OpenGL** to display replacements. Software and Vulkan can collect dumps
but continue to display the original artwork. Tomba USA (`SCUS-94236`) is the
first integrated game target; game projects can supply their own manifest for
the same `psx.hd-textures` plugin.
A title manifest can also ship a pack inside its own package and point the
`pack` resource at it with `default = "<folder>"` (see
[MOD_PACKAGES.md](MOD_PACKAGES.md#owner-selected-resources)); a folder the
player selects still takes precedence.

Tomba provides an [optional drop-in example pack](https://github.com/mstan/TombaRecomp/tree/master/examples/hd-texture-pack)
with five synthetic checkerboards and a README inside its `SCUS-94236` pack
directory. It includes no original game artwork or dumps and remains opt-in.
Copy its `mods` folder into the game's writable directory, then enable the mod
and select OpenGL to see the example title textures.

## Install a pack

1. Open the launcher's **Mods** page and enable **HD Texture Packs**.
2. Under **Texture pack folder**, click **Open folder**. On first use the
   launcher creates `mods/texture-packs/<game-id>` beside the executable, with
   empty `replacements` and `dumps` directories.
3. Copy the pack's replacement PNG, JPEG, or WebP images into `replacements`, preserving their
   filenames. Subdirectories are supported. If the download already contains
   `replacements`, copy that directory's contents into this one.
4. Leave **Load replacements** enabled and **Dump textures** disabled.
5. Select **OpenGL** in Settings, then click **Play**.

**Change folder** selects another pack root. Empty folders are valid; their
`replacements` and `dumps` directories are created when the pack is configured.
You can also select a pack's `replacements` directory directly, with `dumps`
beside it. Keep editable packs outside `mods/bundled`, which builds regenerate.

## Compare replacements in place

Give the preview a key in `config.ini`, beside the other shortcuts:

```ini
[KeyMap]
HdTexturePreview = ]
```

With replacements enabled, press it once to see the original textures and
again to restore the pack. It has no default key and no saved setting.

The renderer keeps tracking uploads and collecting any requested dumps.
The next textured draw uses the selected mode, including for cached images.
Pixels already drawn into a retained background change when the game redraws
that background.

## Dump and edit textures

1. Enable **HD Texture Packs**, disable **Load replacements**, and enable
   **Dump textures**.
2. Click **Play** and visit the scenes you want to capture. The runtime collects
   the used area of each texture source across its lifetime and publishes
   changed captures periodically while playing, including resident backgrounds.
3. Exit the game to finish capture and allow the writer to complete. Copy
   selected PNGs from `dumps` into `replacements`, then edit or
   enlarge them while keeping the filenames, aspect ratio, and an integer
   size multiplier.
4. Enable **Load replacements**, disable **Dump textures**, and click **Play**
   using OpenGL to check the artwork.

The switches apply on **Play**. Restart after adding or editing pack files so
the runtime scans them again. Disabling the mod restores the original artwork.
The plugin does not write replacement pixels into native VRAM or change the
save namespace.

HD replacements and dumping run on the render thread when it is enabled:
residency changes travel with the recorded commands, and native VRAM (CPU
raster under HD authority) is published to the guest at every sync point.
A GP0(A0) upload holds the context from its header to its commit, so its mask
checks and partial readbacks see every earlier draw; that also holds when HD
turns on mid-upload or a savestate restores a state mid-upload. Smooth motion
generates frames with HD replacements too: in-between draws resolve the same
replacements, never write native VRAM and never dump. Dynamic resolution is available.

Capture defaults follow the hashed-name format's usual policy: track uploads,
union their used rectangles per palette, skip direct-color C16 textures, ignore
results smaller than 16x16, and reduce palette ranges to used indices. Small
sprites or parts can therefore be absent until you lower the thresholds.
Dumping texture pages is optional and often produces more duplicate-looking
images. PSX sprites are assembled from texture parts, palettes, and drawing
commands; dumps are editable source textures, not reconstructed characters.

The Tomba example includes an inactive `config.yaml.example`. Copy it to
`config.yaml` at the pack root to choose authoring settings. Option keys go
directly at the YAML root, without an `Options:` section. `Aliases:` can map a
canonical identity to a friendly PNG/JPEG/WebP filename relative to
`replacements`; aliases do not alter the matching identity. See the format
guide for the supported keys and their bounds.

## A second folder on top

A title can put pictures of its own over the player's pack:
`gpu_hd_textures_set_extra_root` in `gpu_hd_textures.h` names a second folder
with `replacements` in it (hashed names). Where both have a picture for the
same texels the second folder's is shown; the pack's, or the original artwork,
fills the rest. The two can have different scales. A draw that lies inside one
picture uses it as it is, a draw across several is composed at the largest of
their scales.

- It works without a pack, with the pack's replacements off, and beside dumping.
  Nothing is ever written to the second folder; dumps go to the pack.
- It can be switched while the game runs, without reading the names of the pack
  again. Its pictures are then decoded when a draw first needs them.
- Uploads are only recorded while a pack or the second folder is on. When it is
  the first to be turned on, a texture that is already in VRAM gets its picture
  at its next upload.
- The pack's `config.yaml` decides how uploads are tracked. The second folder's
  is used when there is no pack or the pack has none. Its aliases always count.
- The original-artwork preview shows the originals for both.
- A Beetle-format pack takes no second folder; the call fails with a message.

## Fades that rewrite a palette

Many games darken a scene, or fade it in and out, by writing changed colours
into its palettes. The file names of a hashed pack know only the original
palettes, so the scene would fall back to the original artwork for as long as
the fade lasts. A title that knows the original colours, usually because the
game keeps them in RAM beside the changed ones, can name them:

```c
static int palette_source(int x, int y, int count, const uint16_t *live, uint16_t *original) {
    if (!is_my_palette_row(x, y, count)) return 0;
    read_guest_halfwords(original, ORIGINAL_PALETTES + ..., count);
    return 1;
}
gpu_hd_textures_set_palette_source(palette_source);   /* gpu_hd_textures.h */
```

It is asked on the emulation thread, once for each row of every upload while a
hashed pack or the second folder is shown with OpenGL, and again after a
savestate load or a rewind step.

- A picture made for the live palette always goes first. Only when there is none
  is the picture of the original palette used.
- The fade is worked out from the two palettes, for red, green and blue apart:
  the original colour times a factor plus an offset. That covers fades from and
  to black, white or another colour. Only the palette entries the picture was
  made for count.
- Where that does not come within the game's own rounding of every live colour
  (a hue shift, a poison tint that mixes the channels), the draw stays native.
- The fade belongs to the draw, not to the picture: it decodes, composes and
  uploads nothing. Coverage and the STP class stay the picture's.
- Native VRAM keeps the game's own colours. Dumping is not affected: it still
  records the live palettes.
- A palette the game copies or draws inside VRAM is not asked about.

Without a palette source nothing changes. `faded_draws` and `unlike_draws` of the
`hd_textures` command count the draws that found their picture this way, and
those whose palette no fade explains.

## Compatibility and diagnostics

Pack artwork is supplied separately. Matching depends on native game pixels
and palettes; a different region or revision may not match. PNG, JPEG, and static WebP are supported,
with a maximum of 8192 pixels per side, 64 MiB encoded, and 64 MiB decoded RGBA.
When a pack opens, up to 512 MiB of decoded pictures are loaded before the game
draws, in file order; the rest are decoded when a draw first needs them. A
title with a much larger pack can change that amount, or turn it off with 0,
before it opens the pack: `gpu_hd_textures_set_preload_limit` in
`gpu_hd_textures.h`.
Unsupported identities, configuration features, or images fall back to the
original artwork. Beetle-keyed RGBA replacements use their own alpha for
coverage: zero alpha is transparent, and occupied artwork can fill holes in
the original low-resolution silhouette. Native texels still supply the STP
bit for PSX blending; replacement coverage never changes native VRAM.
A savestate load or rewind restages VRAM; replaced
upload rectangles already seen in the session are then re-admitted when their
restored words still hash to a replacement's key. That re-hash is bounded: at most
256 rectangles covering at most one VRAM's worth of words (about 1 MiB hashed
per load or rewind step, longest unseen dropped first). Saving a state also writes the upload
residency beside the slot (`*.hdres`, host metadata only, never in the `.pst`),
so a HUD uploaded once per race keeps its replacement when the slot is loaded
in a later session. For Beetle-format packs that needs exactly the VRAM the
state was saved with and the same pack (the sidecar carries a CRC of the
whole native VRAM and the pack's identity, a hash of its replacement keys).
For `texupload` names the sidecar lists the rectangles of the replaced uploads,
and each one returns when its restored words still hash to a replacement's key;
an upload the game had partly overwritten does not. Other loads (a state from
another session without a sidecar, netplay states) need fresh texture uploads
from the game before upload-based
replacements match again; page-based matching remains available. See the
[hashed-name texture format notes](HASHED_TEXTURE_FORMAT.md)
for the exact supported filenames, hashing, alpha behavior, and limitations.

Development builds expose the [TCP `hd_textures` command](TCP_COMMANDS.md).
It reports the selected root, switches, backend support, pack size, and matched,
ready, and applied draw counts. Optional integer fields `replacements: 0|1`,
`dump: 0|1`, and `reload: 1` control an already configured pack during a test
session. `pending_dump_sources` counts sources with capture usage awaiting
publication; `dumped_textures` counts queued PNG jobs, which can precede files
appearing. Exit the game to finish capture. Use `present_shot` to capture the composed OpenGL window; native VRAM
screenshots retain the original artwork.
Cache counters report composition hits/builds/pixels, GL uploads/evictions,
decoded images/evictions, and decoded bytes. Repeated builds and uploads in a
stationary scene indicate cache pressure rather than one-time pack loading.

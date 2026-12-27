# Post effects

Elective effects on the composed game image (OpenGL). All of them are off by
default. With none active, nothing below runs and the frame is the stock one.

Every effect is a **chain** of full-screen fragment passes run by one
executor (`runtime/src/gl_postfx.inc`). The stages run in order, each from
a fresh copy of the image:

| stage | switch | chain |
|---|---|---|
| FSR sharpening | `[video] upscaler = "fsr1"` (`PSX_UPSCALER`), only on frames the present upscaled | built-in `fsr_rcas` |
| bloom | `[video] bloom = 0..2` (`PSX_BLOOM`) | built-in `bloom` |
| user | `[video] post_shader = "<file>.pfx"` (`PSX_POST_SHADER`) | your preset |
| AA | `[video] antialiasing_mode = "fxaa" \| "fxaa_hq"` | built-in `fxaa` / `fxaa_hq` |

They run on whichever thread presents (the render thread included), before
hold-last capture, screenshots and the OSD. Smooth motion's generated frames
run bloom and the user chain; AA stays on real frames, as before. Passes
marked `generated reuse` (bloom's bright and blur passes) are not run again
on generated frames: those reuse the last real frame's glow and mask and run
only the rest (bloom's masked composite, over their own picture).

`source` is a full-size copy of the image, made only when a pass that runs
reads it; `source_down` is the image blitted straight to that pass's size.
Bloom reads only `source_down` and composites with `blend screen`, so it never
copies the full image. The executor
owns targets, programs, uniforms and GL state, and puts back everything it
touches.

## Preset format (`.pfx`)

```
pfx 1                              # required first line
pass <name>                        # the last pass writes the window
  shader <file.glsl|builtin:name>  # file paths resolve next to the preset
  input <sampler> <source|source_down|mask|depth|history|previous|title:<name>|<earlier pass>>
  scale <f>                        # target size as a fraction of the game rect (default 1)
  format rgba8|rgba16f             # default rgba8
  filter linear|nearest            # how later passes sample this target
  uniform <name> <f> [f [f [f]]]   # float .. vec4
  blend replace|screen             # last pass: write, or screen o + dst*(1-o)
                                   # onto the window (discard keeps dst exactly)
  generated reuse|run              # Smooth motion generated frames: keep this pass's
                                   # target from the last real frame (default: run)
```

A pass has up to 8 inputs and 16 uniforms, a chain up to 8 `title:` textures.

A shader file is a GLSL 330 fragment body. It is appended to this header:

```glsl
in vec2 v_uv; out vec4 o;      // v_uv: 0..1 over the game rect, bottom-up
uniform vec2 u_rcp, u_size;    // this pass's target: 1/size and size in px
uniform ivec2 u_org;           // window origin of the game rect
uniform sampler2D <sampler>;   // one per input
```

Built-in shaders: `blur` (9-tap Gaussian along `u_dir`, in px), `fxaa`,
`bloom_bright` and `bloom_composite`. The built-in presets are listed in
`runtime/src/postfx_chain.c`. A preset that fails to parse, or a pass that
fails to compile, is logged and its stage skipped.

Example: invert the image.

```
pfx 1
pass invert
  shader invert.glsl
  input u_tex source
```

with `invert.glsl` containing:

```glsl
void main(){ o = vec4(1.0 - texelFetch(u_tex, ivec2(gl_FragCoord.xy) - u_org, 0).rgb, 1.0); }
```

## FSR 1 upscaling

`[video] upscaler = "off" | "fsr1"` (default off; `PSX_UPSCALER` overrides
it for the run) and `[video] fsr_sharpness = 0..100` (default 90, which is
AMD's 0.2 stops; `PSX_FSR_SHARPNESS`). The player sets both with the
**Upscaling** and **FSR sharpness** settings (Display / Image filtering,
`video.upscaler` / `video.fsr_sharpness`); Game default keeps the title's
value. OpenGL only, presentation only: guest VRAM,
readbacks and netplay digests are unchanged.

FSR 1 is AMD FidelityFX Super Resolution 1.0 (`ffx_fsr1.h`, MIT), in two
parts:

- **EASU** (edge adaptive spatial upsampling) replaces the present's sample
  (`PRESENT_FS`, `u_sharp == 4`). `present_target_quad` selects it for
  rendered content whenever the image, at its internal scale, is smaller
  than the output rect on one axis and larger on neither. A supersampled
  image (internal resolution above the window) keeps the area resolve, and
  an already-composed window image (hold-last) is never resampled. Taps
  clamp to the presented source rect.
- **RCAS** (robust contrast adaptive sharpening) is the built-in `fsr_rcas`
  chain, the first post stage, run only on frames that went through EASU,
  at window resolution, without the optional noise removal.

It is meant for a lower Internal Resolution on a slow GPU (e.g. 1x or 2x on
a large window); at the default 4x on a typical window nothing is upscaled
and FSR does not engage. FSR sharpens the PS1 dither pattern too, so
Dithering Off suits it. Debug server: `{"cmd":"upscaler"}` reads mode,
sharpness, `engaged` (the last frame went through EASU) and the EASU/RCAS
counters; `"mode"` / `"sharpness"` set them live.

## The mask input

`mask` is 1 where the last thing drawn was a 3D primitive (proven from GTE
data, so it needs PGXP geometry) or an additive semi-transparent primitive
(blend modes 1 and 3). It is 0 where an opaque 2D primitive drew last, such as
a sprite, a fill or the HUD. The solid texels (STP=0) of a semi-transparent
textured 2D primitive count as opaque; its blended texels keep the mark of what
shows through them (modes 1 and 3 set it), and so does an untextured
semi-transparent primitive. Only while an active chain reads `mask` does every
draw keep that mark in stencil bit 1 (bit 0 is the PS1 mask-bit mirror). The
mark follows the picture through native-wide centre copies and Smooth motion
surfaces. At a real frame's present it is resolved in the presented surface's
own pixels (an R8 target sharing that surface's depth-stencil renderbuffer,
so no depth-stencil blit, which costs the CPU milliseconds on macOS) and mapped
to a window-sized R8 texture. Native-wide takes the centre's marks from the
hr surface directly. An in-between picture of `smooth_motion` is drawn with marks
and, for `depth`, a depth buffer of its own; generated frames reuse the newer real
frame's mask. A chain that does not read `mask` costs none of this.

Bloom uses the mask at both ends: only lit pixels feed its bright pass, and
only lit pixels take the glow back. HUD pixels are therefore never changed,
even next to a lamp.

## Depth, history, time and live uniforms

- `input <sampler> depth`: view depth `sz` (GTE screen z) of the presented frame, R32F at window
  size, rebuilt from the surfaces' PGXP depth (`zn = 1 - 512/(sz + 256)`); 0 where nothing 3D drew.
  Only built while a loaded chain reads it.
- `input <sampler> history`: this pass's own target from the last real frame (trails, temporal
  filters), including the final window pass. Generated frames do not update it. History starts empty after loading or resizing.
- `u_time` (host seconds since the chain first drew, reset on reload) and `u_proj` (the picture's GTE projection: `240/H`,
  screen centre in uv, aspect) are declared in every pass.
- Live uniforms: a title sets a preset `uniform` from game state with
  `psx_host_set_post_uniform(name, x, y, z, w)` (`host_overlay.h`), e.g. a light source projected
  to the screen; the preset value is the default until the first call. Up to 32 names. It counts from
  the next picture that is presented; an unchanged picture is not drawn again for it.

### Values that belong to a picture

The title is a picture or more ahead of the one on screen: two buffers, a render thread and Smooth
motion each add to that. A camera set with the call above therefore lands on an older picture.
`psx_host_set_picture_uniform(name, x, y, z, w)` sets the same kind of value for the picture being
drawn: set it before that picture's draw list starts. `u_proj` always works this way.

- The values are taken when a DMA list starts, or at a draw outside a list, and kept for the picture
  the polygons, lines and rectangles go into. They are shown with that picture and no other.
- Smooth motion's in-between pictures get the linear mix of the two pictures' values, at the same
  point between them as the geometry.
- A picture made only by copying images into VRAM keeps the values of the last one drawn there. Switch
  effects off with `psx_host_set_post_uniform`. The last call for a name decides which kind it is.
- Until a buffer was presented once, the latest values are used.
- Both eyes of a stereo picture get the same values.

`psx_host_get_post_uniform(name, out)` reads a value back.

## Textures the title makes

`input u_sun title:sun` reads a texture the title draws itself, for example a shadow map or models
of its own. It registers one callback:

```c
unsigned my_texture(const char *name, int width, int height, void *ctx);  /* GL texture, 0 = none */
psx_host_set_post_texture_cb(my_texture, ctx);
```

It is called on the thread that presents, with the context current, once per name and picture
(in-between ones too) before the chain runs, and only for names the loaded chain reads. `width` and
`height` are the game picture in window pixels. Inside it `psx_host_get_post_uniform` gives the values
of the picture being shown, `u_proj` too. If any texture is 0, or no callback is registered, the chain
is skipped for that picture. The renderer puts the GL state back afterwards; `host_overlay.h` lists
what that covers. OpenGL ES works the same. After a new context (`psx_host_gl_context_number`) the
title makes its objects again. OpenGL only.

## Tests

- `gl_post_picture_test`: values and `u_proj` that belong to a picture (two buffers, one drawing area
  over both, native-wide, render thread, Smooth motion's mix), and textures the title makes, with the
  GL state compared before and after.
- `postfx_chain_test`: the format, built-in presets, errors and file import.
- `gl_bloom_test`: bloom on 2D, additive and 3D primitives, plus a HUD beside
  and over a lamp. Also an imported chain (byte-exact invert), the mask input
  (the HUD unlit, the 3D scene lit; solid, blended and empty texels of
  semi-transparent sprites in both batching tiers), a bad preset, a pass that does not
  compile, and GL state restored with every stage on. It runs on the caller
  thread and on the render thread.
- `gl_post_aa_test`: FXAA on the pipeline. Its output is byte-identical to
  the former fixed pass.

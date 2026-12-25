# Android

The runtime builds for Android as a library, `libmain.so`, that SDL's
`SDLActivity` loads. SDL3 is linked in. The app around it (its activity, touch
buttons, first-start screens and packaging) is the title's own.

- 64-bit ARM only, Android 8.0 (API 26) or newer.
- The picture needs OpenGL ES 3.0. A device without it, or
  `video.renderer = "software"`, gets the software renderer.
- **Not yet run on a phone.** See [What is checked](#what-is-checked).

## Build

NDK r28 or newer, Ninja and a `clang` for your own computer. Configure as for
any other build, with the NDK's toolchain file:

```sh
cmake -S . -B build-android -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static \
  -DPSXRECOMP_HOST_C_COMPILER=clang -DPSXRECOMP_HOST_CXX_COMPILER=clang++
```

zlib and SDL3 are always fetched (or taken from `third_party/`), never the
system's. There is no compiler on a phone: overlays must be compiled into the
library, as for a release ([COMPILING_OVERLAYS.md](COMPILING_OVERLAYS.md)).

## The app

- **Java.** Use the `org.libsdl.app` files of the same SDL version, from the
  fetched source: `_deps/sdl3-src/android-project/app/src/main/java`. The library
  name is `main`, the function `SDL_main`; both are `SDLActivity`'s defaults.
- **Files.** An APK is not a folder, so the app unpacks what a desktop release
  has beside its program (`game.toml`, `assets/`, `bios/`, `mods/bundled/`) before it
  starts the game. The game looks for them in its data folder, or without one in
  `Context.getFilesDir()`.
- **Arguments.** `SDLActivity.getArguments()` returns the usual options, for
  example `--data-dir <folder>` and `--disc <file>`. Both must be real paths: a
  `content://` address does not work. See [DATA_FOLDER.md](DATA_FOLDER.md).
- **Before the activity.** Some app frameworks load `libmain.so` as soon as the
  process starts (.NET for Android does this with every library that has
  `JNI_OnLoad`). Static initialisers then run before the activity can set an
  environment variable or pass `--data-dir`. The runtime reads both in `main`, so
  it is not affected. Title code must not look for the data folder in a static
  initialiser either. If it has to, set `RECOMP_DATA_DIR` in a `ContentProvider`
  in the game's process with a high `initOrder`, which runs before the libraries
  are loaded.
- **Restart from the menu.** A library cannot start its process again. After
  everything is saved, `SDLActivity.onUnhandledMessage(0x8001, 0)` is called. The
  app starts the game activity again and ends this process. If nothing happens
  within five seconds, the game ends.
- **Controls.** The game reads SDL gamepads. Touch buttons can be a virtual one
  (`SDL_AttachVirtualJoystick`, type gamepad), attached at any time.
- **Messages** go to logcat with the tag `psxrecomp`. With `--log-file <file>`
  they are also written there, for a problem report: at most 1 MB, the start and
  the newest lines. The file of the run before is kept: `logs/game.log` becomes
  `logs/game-previous.log`.
- **Crashes.** The first line in the log is `psxrecomp: crash: signal .. pc
  program+0x..`, with the place inside `libmain.so`. The run report
  (`psx_last_run_report.json`) follows, and then Android's own crash record,
  which the app can read with `ActivityManager.getHistoricalProcessExitReasons`.

## Leaving the game and coming back

As the app leaves the screen, memory cards and the game's own options are
written, the sound stops and the game stands still. When it is back it goes on
from the same moment.

Android normally keeps the graphics context. If it does not, the renderer is
made again and filled from the guest's video memory, which is complete in
memory. The same happens when pictures no longer reach the screen and binding the
context to the window again (tried once a second) does not help. Pictures that a
title's own code uploaded (a native HUD, texture banks) are not made again: such
a title must upload them. If no renderer can be made, the game asks for a
restart.

`present_thread` is off on Android: it would hold a second graphics context,
which SDL does not put away with the first.

## Quitting

The game ends with `exit()`, which writes the run report and destroys the static
C++ objects while Android's own thread still runs. What a title's native methods
use when Java calls them must therefore be atomics or objects that are never
destroyed: on Android, locking a destroyed `std::mutex` ends the app as a crash.

## OpenGL ES

`PSX_GL_ES` builds the OpenGL renderer for OpenGL ES 3.0. It is always on for
Android and can be turned on for a desktop build. The renderer needs nothing that
3.0 does not promise, so every device draws the same way. Two things differ from
the desktop build:

- Semi-transparent textures are drawn in two passes: ES has dual-source blending
  only as an extension. Same picture.
- Interpolation without perspective is made in the shader. ES has it only as an
  extension, which Qualcomm drivers offer and then refuse in an ES 3.0 shader.
  Colours can differ by a few 8-bit steps in the widescreen margins with smooth
  motion.

A device without colour buffers with fractions gets bloom in 8 bits per colour,
and its post effects get no depth picture. `PSX_GL_ES_PLAIN=1` in the environment
pretends to be such a device.

If the renderer cannot start at all, the software renderer takes over and
`gl_renderer_failure()` says why, with the driver's name. Show that in a problem
report. The in-game menu is then there only if its provider paints into memory
(`picture` in `psx_menu_host.h`), and touch overlays drawn with OpenGL are absent,
so touch input must not wait for them. A pause those buttons need goes through
`psx_host_pause_request` (`host_overlay.h`), which works without a menu.

## Stack

Android gives an app's threads 1 MB of stack. The game runs on a thread of its
own with 64 MB, as in the Windows builds, and the stacks of its guest threads are
inside that thread's: Java refuses calls that come from a stack it does not know.

## What is checked

- The build and link for API 26.
- The guest thread switch (`psx_fiber_test` with `PSX_FIBER_ARM64_ASM`), on a
  64-bit ARM Linux computer.
- The renderer tests on OpenGL ES, on a desktop graphics card.
- Its start with a driver that lacks or refuses things (`gl_es_start_test`), and
  that it uses no extension's shader and no call beyond OpenGL ES 3.0. No device
  with only 3.0 was tried.
- The order of events when the app is left and comes back, and the log file
  (`host_android_test`), on a computer.
- A lost graphics context and a window that no picture reaches
  (`gl_context_restart_test`; `gl_restart_context` on the debug server does the
  first to a running game).

Never checked so far: a real phone or its graphics driver, sound, touch, leaving
the app and coming back, and speed.

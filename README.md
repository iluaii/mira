# mira

Living shader wallpaper for a second monitor under [fwm](https://github.com/iluaii/fwm).

Every scene is a fragment shader generated from a 64-bit seed: a *family*
(domain-warped noise, Julia sets, kaleidoscopic IFS, gyroid tunnels, raymarched
fields of shapes, voronoi glass, truchet flows, Karl Sims random expressions,
ribbons, starfields, ink…), a chain of *space operations* (kaleidoscope, fold,
circle inversion, Möbius, log-polar, twist, tiling…), a colour mode and a
feedback mode. Sixteen parameters keep drifting inside a scene, so it never
loops.

Half the scenes (by default) are built on the wallpaper fwm shows on that
monitor: frozen over with refracting ice facets and frost that grows and
recedes, under a sheet of moving water, lensed by drifting black holes with
accretion disks, melted through the feedback loop, folded into kaleidoscopes
and Droste spirals, broken into shards, halftoned, split into chromatic waves,
or wrapped round a turning planet. Picking a new wallpaper in fwm reaches mira
within a few seconds. The top bit of a seed says which kind it is, so a seed
always means the same picture.

Three kinds are not shaders but simulations that grow instead of looping
(compute shaders, GLES 3.1): **slime** — 400k Physarum agents of up to three
species laying and following trails, some of them drawn to the bright parts of
the wallpaper; **reaction** — Gray-Scott reaction-diffusion (coral, mitosis,
worms, mazes…) whose feed rate follows the wallpaper; **fluid** — stable
fluids in which the wallpaper is the paint.

What drives it, each link with its own weight in `[react]`:

- **windows** on the mirrored monitor bend the picture where they stand
  (swirl, lens, ripple or pinch), push the fluid, seed the reaction and lure
  the slime; opening and closing windows jolt the parameters; focus pulses;
- **desktops** — every fwm desktop has its own world for the day;
- **sound** — whatever is playing (the monitor of the default sink): bass
  swells the scene, beats kick and flash it, treble sparkles;
- **ambient** — mira watches the other monitor (small and slow, through
  ext-image-copy-capture): its colour tints the picture like ambilight, and
  with `[ambient] picture = true` (off by default) a playing film is bent
  instead of the wallpaper;
- **cursor** (off by default) — the pointer swirls the scene, clicks splash;
- **time** — dimmer and slower at night;
- **taste** — `mira fav` is a like, skipping a scene within 30 s is a dislike;
  mira weights kinds accordingly and sometimes breeds two favourites (a seed
  is a genome: kind, shape, space bending, colour and behaviour genes).

Scenes crossfade every `busy_duration` seconds while you use the computer and
every `duration` once you have been idle for `idle` seconds.

A lag guard (`[guard]`) times mira's own frames on the GPU: over `budget_ms`
the render scale steps down (then the fps), and climbs back once there is room
again. When other programs keep the GPU busy (a game), mira drops to
`yield_fps` to leave it room.

It is a `background` layer-shell surface: under every window, never focused,
clicks fall through. When nothing of it is visible the compositor stops asking
for frames and it draws nothing.

## Build

```sh
cmake -S . -B build -G Ninja && ninja -C build
cmake --install build --prefix ~/.local
```

Needs wayland-client, wayland-cursor, wayland-egl, EGL, GLES 3 (3.1 for the
slime), zlib, libpulse-simple, wayland-scanner, and ffmpeg at run time to
decode the wallpaper.

## Use

```sh
mira                 # run (fwm [startup] exec)
mira next            # new scene
mira fav             # like the current scene
mira show SEED|KIND  # crossfade to a seed or a kind: mira show ice
mira now             # what is on screen
mira outputs         # list monitors
mira output NAME     # move mira to another monitor
mira config          # write the commented config with every setting
mira kinds           # every kind, its weight and the learnt taste
mira shot [SEED|KIND] [-t SEC] [-o FILE] [-s WxH]   # render offscreen to PNG
mira sheet [N] [SEED] [FILE] [KIND]                 # contact sheet
mira check [N]                                      # compile scenes, run sims
```

## Config

`~/.config/mira/config.toml`; `mira config` writes it with a comment on every
key. Sections: `[general]` (monitor, fps, render scale), `[scenes]` (timing,
shares of abstract / wallpaper / simulation), `[families]` (a weight per
kind, 0 removes it), `[react]` (what drives what), `[audio]`, `[ambient]`,
`[wallpaper]`, `[time]`, `[taste]`, `[sim]`, `[guard]`. Edits apply within two seconds;
changing the monitor or the scale restarts mira on its own.

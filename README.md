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

The desktop drives it. Windows on the mirrored monitor bend the picture where
they stand (swirl, lens, ripple or pinch — the scene decides), opening and
closing windows jolt the parameters, focus makes a window pulse, every fwm
desktop has its own world for the day, and colours lean towards the palette
fwm derives from the wallpaper. With nothing happening for `idle` seconds the
scenes start to crossfade on their own.

It is a `background` layer-shell surface: under every window, never focused,
clicks fall through. When nothing of it is visible the compositor stops asking
for frames and it draws nothing.

## Build

```sh
cmake -S . -B build -G Ninja && ninja -C build
cmake --install build --prefix ~/.local
```

Needs wayland-client, wayland-egl, EGL, GLES 3, zlib, wayland-scanner, and
ffmpeg at run time to decode the wallpaper.

## Use

```sh
mira               # run (put it in fwm's [startup] exec)
mira next          # crossfade to a new random scene
mira fav           # save the current scene to ~/.local/state/mira/favorites
mira show 0x...    # crossfade to a given seed
mira shot [SEED] [-t SEC] [-o FILE] [-s WxH]   # render offscreen to PNG
mira sheet [N] [SEED] [FILE]                   # contact sheet of N scenes
mira check [N]                                 # compile N scenes, report failures
```

## Config

`~/.config/mira/config.toml`, flat keys:

| key | default | |
|---|---|---|
| `output` | smallest monitor | where mira lives |
| `mirror` | any other monitor | whose windows drive the picture |
| `fps` | 30 | frame cap |
| `scale` | 2.0 | render resolution relative to the monitor; above 1 is supersampling |
| `opacity` | 1.0 | below 1 the wallpaper shows through |
| `idle` | 60 | seconds without events before scenes rotate |
| `scene` | 150 | seconds per scene while idle |
| `transition` | 12 | crossfade seconds |
| `speed` | 1.0 | time multiplier |
| `theme` | 1.0 | pull towards fwm's palette, 0..1 |
| `favorites` | 0.25 | chance an idle rotation picks a favourite |
| `wallpaper` | 0.5 | share of scenes built on the wallpaper |
| `wallpaper_path` | fwm's | image to use instead of what fwm shows |
| `seed` | random | first scene |

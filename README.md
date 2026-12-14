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

Seven kinds are not shaders but simulations that grow instead of looping:
**slime** — 400k Physarum agents laying and following trails; **reaction** —
Gray-Scott reaction-diffusion whose feed rate follows the wallpaper; **fluid**
— stable fluids in which the wallpaper is the paint; **lenia** — continuous
Game of Life, colonies of soft creatures; **life** — particle life, coloured
particles that attract and repel by a random rule table until organisms
assemble; **flock** — boids, murmurations that swirl round the windows and
scatter on beats; **sand** — the wallpaper crumbles into sand, piles up on
shelves at the tops of windows, and drains away.

**Space** is a group of its own (`mira off space` hides it): drifting
**nebulae** of glowing gas and dark dust, turning spiral **galaxies**, **mira**
— the star this is named after, a pulsing red giant with its bow shock, its
13-light-year tail and a white dwarf feeding on it — the **sun** close up with
granulation, sunspots and prominences, **aurora** over mountains or a lake, and
**collision**: two galaxies of tens of thousands of stars meeting under real
gravity, pulling out tidal tails and merging.

**Labyrinth** is another group (`mira off labyrinth`): paper cut-out worlds
in stop-motion. Every shape has a white paper rim, an ink edge and a drop
shadow, moves on whole frames (6–12 a second) and twitches a little on each one,
under halftone and paper grain. Lines of an invented script run along banners
and walls. **collage** — flowers, eyes that look around and blink, scissors
that snip, keys, clocks running at the wrong speed, butterflies, sweets
drifting in three layers over a sunburst, a checkerboard, a spiral or a wall of
writing, sometimes round a great turning flower with an eye; **garden** —
thorny vines with roses under a paper sun, butterflies flapping over hedges;
**sweets** — candies, lollipops and donuts on stripes and polka dots under
dripping cream; **corridor** — an endless walk through doorways over a
checkerboard floor, eyes watching from the dark.

Now and then the labyrinth leaks: a paper **visitor** wanders over whatever
else is on screen — a cut-out drifting across a nebula, a swarm of paper
butterflies, an eye opening in the sky, petals falling — in the same
stop-motion. About once in `[scenes] visitors` seconds (300); `mira off
visitors` stops them, `mira visit` calls one now. They are drawn over the
finished picture, so seeds keep their meaning.

Over any scene there can be **weather**: snow that settles in drifts on the
tops of the other monitor's windows and along the bottom, rain running down
the glass and bending the picture, storms with lightning. `auto` follows the
real weather when `[weather] online` is on (open-meteo.com, coordinates from
the config) and otherwise snows in winter.

While music plays, its **cover art** recolours the shader scenes.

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
  `mira pfav` saves the current scene straight to them. `mira passive` keeps favourites without showing or breeding them
  (`mira active` puts them back, `mira favs` lists both).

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
mira kinds           # every kind, on or off, and the learnt taste
mira off ice planet  # never show these (also: abstract / wallpaper / simulation / space / labyrinth)
mira on ice          # show them again
mira prev            # back to the scene before
mira visit           # a paper visitor now (mira off visitors / on visitors)
mira weather snow    # auto / snow / rain / storm / off / toggle
mira set SECTION KEY VALUE                          # any setting from the shell
mira record [now|SEED|KIND] [-t SEC] [-s WxH] [--phone] [-o FILE.mp4]
mira shot [SEED|KIND] [-t SEC] [-o FILE] [-s WxH]   # render offscreen to PNG
mira sheet [N] [SEED] [FILE] [KIND]                 # contact sheet
mira check [N]                                      # compile scenes, run sims
```

## Config

`~/.config/mira/config.toml`; `mira config` writes it with a comment on every
key. Sections: `[general]` (monitor, fps, render scale), `[scenes]` (timing,
shares of abstract / wallpaper / simulation / space / labyrinth), `[families]` (a weight per
kind, 0 removes it), `[react]` (what drives what), `[audio]`, `[ambient]`,
`[wallpaper]`, `[time]`, `[taste]`, `[sim]`, `[music]`, `[weather]`, `[guard]`.
Every kind in `[families]` is a switch (`true` / `false`) or a weight. Edits apply within two seconds;
changing the monitor or the scale restarts mira on its own.

## Android

`android/` builds mira as a live wallpaper for phones (Android 7+, GLES 3):
the same scenes, simulations and weather, with the finger in place of
windows and the pointer. See [android/README.md](android/README.md).

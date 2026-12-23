# Animation previews

Each animation has a short lowercase name, such as `idle` or `charging`:

- **`.gif`** — looping 240 × 240, 20 fps preview embedded in the main README.
- **`.mp4`** — 466 × 466, 60 fps video linked from the gallery.

All previews have a black circular face on a charcoal background, matching the
StopWatch geometry. The circle is baked into the pixels, so it remains visible
without custom CSS. GIFs retain each video's full duration and use a compact
grayscale palette. The videos show the firmware renderer, not hardware refresh
timing.

## Regenerate

From the repository root, rebuild the charging video and GIF with a C++17
compiler, FFmpeg, and Python 3 installed:

```sh
./tools/preview/charging.sh
```

This runs the charging animation through the host display adapter. The
7.2-second reaction has a short idle lead-in and time to see the normal return.

Regenerate every README GIF from the existing MP4s:

```sh
python3 tools/preview/gallery.py
```

Or regenerate selected GIFs:

```sh
python3 tools/preview/gallery.py idle charging
```

The GIF generator uses Python's standard library and FFmpeg. Existing expression
MP4s are retained source previews; host capture scripts regenerate
the charging and dizzy videos.

Rebuild the dizzy video and GIF with `./tools/preview/dizzy.sh`. It shows ten
rapid horizontal swings (including the four buffered during detection), then
no further input while Mimo finishes the queued bounces and settles.

The shake queue holds up to 16 pending swings. Sustained input beyond that
replaces the last pending swing with the newest direction, keeping memory and
playback delay bounded. Quiet motion coasts before the home spring gradually
returns. Sensor playback waits at least 3.5 seconds after quiet, then returns
when settled, with a 10-second maximum quiet tail.

Run the host physics regression checks with:

```sh
c++ -std=c++17 -Isrc tests/dizzy_motion.cpp -o /tmp/mimo-dizzy-test
/tmp/mimo-dizzy-test
```

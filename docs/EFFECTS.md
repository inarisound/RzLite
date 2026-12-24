# How the effects were matched to Synapse

Synapse draws all effects on the PC with `RzLightingEngineApi` and streams frames to the mouse. That library was run
offline with the parameters Synapse passes for the Basilisk (taken from its JavaScript and logs), and its frames were
recorded for up to 42 seconds per effect. The rules below come from those recordings and from reading the decompiled
effect classes. RzLite contains its own implementation; no Razer file is used or shipped.

One step is 40 ms. The Basilisk's 13 LEDs sit on a grid of 7 rows (front to back) and 5 columns.

| Effect | Rule |
|---|---|
| Fire | One fixed loop of 100 flame steps (20 s), the same on every start: heat is `rand() % 192 + 32` from the C runtime with its default seed, 23 values per step, of which columns 0, 2 and 4 show on this mouse. Every 5 frames the heat moves one row forward and cools by a fixed amount per row. Color depends on the place, brightness on the heat |
| Starlight | Every 1/8 of the longest life, 0 to (7 minus current) new stars start on random grid cells, with random life and 20 to 99 % strength. Most cells have no LED, so few stars are visible |
| Tidal | Gradient of 125 steps moving along 160 degrees |
| Wave | Gradient of 25 steps, one turn per second |
| Breathing | 7 s per color: dark, rise, hold, fall |
| Spectrum | Ten color stops over 37.7 s |
| Audio meter | Whole mouse in one color of a green, yellow, red gradient; rises at once, falls to zero in one second |

Fire is identical to the original: 400 consecutive frames as sent to the mouse, 13 LEDs, largest difference 0.
Measured difference of the others (0 to 255, after aligning the start): Wave 0, Breathing 0, Tidal 0.6,
Spectrum within 1. Starlight is random; its average number of lit LEDs is 1.37 against 1.34 over short recordings.

Synapse's lighting driver passes the frames on unchanged, one every 40 ms. RzLite sends them from a thread of its own
with a high resolution timer, always exactly one step further than the frame before. An earlier version used the
engine thread: 25 % of the frames skipped a step and gaps reached 349 ms, visible as sudden bursts of light.
Set `RZLITE_TRACE` to a file name to log every frame that is sent.

Audio meter was only read from the code, because the
offline engine had no sound to react to. Reactive always uses the version inside the mouse. Color wheel, Paint and
Battery level are not offered by Synapse for this mouse.

## Smart Dimming

Synapse's *Smart Dimming* is a setting stored in the mouse (command `3,07,13`: profile, on, mode). While the mouse moves, the
firmware lowers the live brightness to a quarter (0x54 to 0x15 on this mouse), and jumps back shortly after it stops. This is
visible as a burst of light. It stayed active under RzLite until it was found by listening to Synapse and the mouse live.
RzLite now switches it off and offers *Dim while the mouse moves* instead, which fades over about a second for
effects drawn by RzLite. Effects that run inside the mouse can only use the abrupt version.

A live recording of Synapse also confirmed that its Fire frames are the ones described above, bit for bit.

## Fireplace

Not a Synapse effect. Smooth random curves for the whole hearth, for three tongues of warmth that drift from the palm to the
front, and for each light, plus rare soft flare-ups. Embers have inertia: at normal speed a light changes by about 5 of 255
per frame at most, against 46 in Synapse's Fire, and never goes dark. *Speed* and *Liveliness* change its character.

## Fading and waking up

An LED only knows whole steps, and the mouse multiplies every value with the brightness setting. At 33% brightness a dim orange of
2 : 0.7 used to be sent as 2 : 1, which looks green. `Dimmer` handles the last dozen steps: the strongest channel leads, the others are
rounded down to its color, every light takes its steps at its own moment, and the flames calm down like embers.
At full light the frames are not touched.

A waking mouse shows its stored effect until RzLite has reconnected (about a second). While RzLite runs it therefore stores
"off" for effects drawn by the PC, and the lights then glow up over three seconds. When RzLite closes and the mouse is awake, it stores the
stand-in effect again, so the mouse is not dark on its own.

Both times belong to the lighting and are saved with a preset: *Fade out* 0 to 60 s (default 30), *Glow up* 0 to 10 s (default 3).
In `RzLite.ini` they are the last two numbers of a `light=` line before the colors, in tenths of a second.
Effects that run inside the mouse switch on and off at once.

## Switching presets

Storing an effect in the mouse also shows it, and an earlier version faded every effect in from black over three seconds:
a switch looked dim and greenish at first. Now the running animation blends into the new one over half a second, and the
stand-in effect is stored with a single write, followed at once by the command that returns to the animation.

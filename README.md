*From inarisound with love ❤️*

# RzLite

**A tiny open source replacement for Razer Synapse on Windows, with a built-in MCP server so AI agents can set up your mouse.**

Buttons, lighting, DPI, polling rate and battery in one exe of about 1 MB. No installer, no account, no background service, no kernel driver, no network access.

> Unofficial. Not made or endorsed by Razer.

![Lighting page of RzLite](docs/images/lighting.png)

## Why this exists

1. **Performance.** Setting up a mouse should not need a heavy software suite. RzLite is one small native program that sleeps in the tray until something happens.
2. **AI agents can help.** RzLite speaks [MCP](https://modelcontextprotocol.io), so any agent that supports it can change profiles, buttons, lighting and power settings for you, or read the battery history and suggest improvements. Not tied to one vendor.
3. **Really open, and a starting point.** Everything is here: code, protocol notes and tests. If something does not work the way you like, change it. If you own a different Razer mouse, use this as the base.

## Supported mice

| Mouse | USB ids (cable / receiver) |
|---|---|
| Razer Basilisk V3 Pro 35K | 1532:00CC / 1532:00CD |
| Razer Viper V4 Pro | 1532:00E5 / 1532:00E6 |

> **Tested only on these two mice**, on Windows 11. Any other mouse is ignored: RzLite sends it nothing.
> Other models can be added, for example with the help of an AI agent and the mouse plugged in.
> [docs/ADDING_A_MOUSE.md](docs/ADDING_A_MOUSE.md) explains how, and [AGENTS.md](AGENTS.md) tells agents what to watch out for.

## What it does better

- **Light on the PC.** 11 to 22 MB of memory in the tray, and under 0.5 % of one CPU core while drawing an animated effect. Close to nothing otherwise.
- **Settings live in the mouse.** Synapse keeps part of the behaviour on the PC. RzLite stores everything in the mouse's own memory, reads it back after every write, and checks again whenever the mouse wakes up. The tests cut the power at every single step of that.
- **The original Fire, frame by frame.** RzLite's own implementation gave the same 400 frames as Synapse's engine, with no difference. Wave and Breathing match too.
- **No bursts of light.** The mouse's *Smart Dimming* jumps between two brightness levels when you start and stop moving. RzLite fades instead.
- **Colors stay true when dim.** Dim orange tends to turn green on LEDs. RzLite keeps the color down to the last step.
- **Soft sleep and wake.** Lights burn down when the mouse rests and glow up when you touch it. Both times are part of each preset, with a *Try* button.
- **Your own presets.** Edit colors, gradients, speed, flame height and direction, and save them under your own name.
- **Battery saver that keeps the lighting.** Soft light while moving, dark at rest, quicker sleep, and a lower polling rate outside games.
- **Automatic polling rate.** Full speed in games, 125 Hz (or what you choose) everywhere else.
- **Measured battery life.** A small local record shows how many hours a charge really lasts with each profile.
- **Takes your Synapse profiles with it.** Buttons, lighting, DPI, polling rate and wheel settings are imported.

## Screenshots

| | |
|---|---|
| ![Buttons](docs/images/buttons.png)<br>Buttons | ![Sleep and wake](docs/images/sleep-wake.png)<br>Sleep & wake, saved per preset |
| ![Performance](docs/images/performance.png)<br>DPI and polling rate | ![Battery](docs/images/battery.png)<br>Battery |

Taken in demo mode (`RzLite.exe --demo`), so the battery numbers are examples.

## Get started

1. Download `RzLite.exe` from the [latest release](../../releases/latest) and put it in a folder of its own.
2. Exit Razer Synapse if you have it. Two programs setting up the same mouse overwrite each other.
3. Run `RzLite.exe`. It lives in the tray; click the icon to open the window.

The exe is not signed, so Windows may warn you the first time. You can also [build it yourself](#build).
On the first run it takes over your Synapse 4 profiles if there are any, otherwise the settings stored in the mouse.
Your settings are kept in `RzLite.ini` next to the exe, with the previous version in `RzLite.ini.bak`.
To see the window without a mouse, run `RzLite.exe --demo`.

## AI agents (MCP)

Settings > *Copy agent setup* gives you this block for the MCP settings of your agent:

```json
{ "mcpServers": { "rzlite": { "command": "C:\\path\\to\\RzLite.exe", "args": ["--mcp"] } } }
```

Then ask for things like *"make the thumb paddle Ctrl+C"*, *"give me a slow blue fire"* or *"look at my battery history and make it last longer"*.
There is no network port; requests stay on your PC. The full list of tools is in [docs/MCP.md](docs/MCP.md).

## Details

### Import from Synapse

Profile menu > *Import my profiles from Razer Synapse*. Reads Synapse's local database without changing it:
buttons, lighting, DPI, polling rate, wheel and receiver LEDs. Macros and "launch program" buttons are listed as
not carried over, because Synapse runs those on the PC.

### Lighting that needs RzLite running

Static, Breathing, Spectrum, Wave and Reactive run inside the mouse. The mouse firmware rejects Fireplace, Fire, Starlight,
Tidal, Audio meter, Color wheel, Paint and Battery level; Synapse draws those on the PC and so does RzLite
(25 small packets per second). A similar effect is stored in the mouse for when RzLite is not running.
Audio meter only reads the volume level Windows already measures; nothing is recorded.

### Battery saver

One switch on the *Battery* page. It keeps the lighting effect and saves around it:

- soft light (a quarter) while the mouse is being moved, when your hand covers it anyway; it fades, it does not jump
- once the mouse rests, the light burns down over 30 seconds and is off after one minute; the first movement lets it glow up again
- 125 Hz outside games, full speed in games
- the mouse sleeps after 2 minutes instead of 5

"Rests" means this mouse: typing or using another mouse does not keep its lights on. RzLite asks Windows for one mouse
packet at a time, so a busy mouse costs two wake-ups per second and a resting one none.
Effects that run inside the mouse cannot fade and simply switch off.

### Battery record

RzLite notes the battery level with the active profile, polling rate and light state in `RzLite.battery.csv` next to its
settings file. A line is written when something changes and every 15 minutes while the mouse is awake; at 1 MB a new file
starts and one old one is kept. The *Battery* page shows the measured hours per charge for each profile, and agents can
read it with `get_battery_history`. It also supplies the last known charge of a mouse that is asleep when RzLite starts. Charging, restarts and time while the PC slept are left out. It never leaves your PC.

### Sleep & wake

*Lighting* > *Sleep & wake* > *Edit*: when the lights go off at rest, how slowly they fade out and how slowly they glow up again.
The two times are saved with each preset; *Try* plays them right away on the mouse. Agents use `fade_out_seconds` and
`glow_up_seconds` in `set_lighting` and `save_preset`.

### Automatic polling rate

*Performance > Polling rate > Automatic for games*. A game is any full-screen program (browsers and video players
excluded) or a program you add. The switch is temporary and is not written to the mouse's memory. RzLite is told by
Windows when the front window changes, and waits 5 seconds before slowing down after a game.

### Razer Synapse

Do not let Synapse manage the same mice at the same time: it switches them to its own mode and sends its own settings.
RzLite checks again after a wake-up if Synapse is running, but the clean solution is to exit Synapse and turn off its
startup entry. Other Razer hardware, such as keyboards, still needs it. For the Razer Stream Controller there is
[LeanDeck](https://github.com/inarisound/LeanDeck).

### Why profiles can get lost, and what RzLite does instead

Synapse puts the mouse in *driver mode*, in which part of the behaviour depends on the PC. After a power drop it has to push
that mode and all settings again. In Synapse's own logs those pushes sometimes timed out and were given up. That is the
most likely reason for profiles that vanish at low battery; it was concluded from logs, not reproduced with an empty battery.

RzLite leaves the mouse in onboard mode. On every wake-up it reads the settings back, writes only what differs, checks the
write, and continues later if the mouse disappears in between.

## Build

Visual Studio 2022 with C++, and CMake:

    cmake -S . -B build -G "Visual Studio 17 2022" -A x64
    cmake --build build --config Release
    build\Release\rzlite_tests.exe

The tests need no mouse. `synimport.exe` prints what an import from Synapse would bring in.
`rzctl.exe` lists interfaces and sends raw commands; see [docs/PROTOCOL.md](docs/PROTOCOL.md).

| Folder | Content |
|---|---|
| `src` | the program: hardware (`hid`), settings (`model`), sync (`session`), effects, window (`ui`), agents (`api`, `mcp`) |
| `tests` | tests with simulated mice |
| `tools` | small command line helpers |
| `docs` | [protocol](docs/PROTOCOL.md), [effects](docs/EFFECTS.md), [MCP](docs/MCP.md), [adding a mouse](docs/ADDING_A_MOUSE.md) |

## Limits

- Not there: macros, Chroma game effects, lighting that follows the screen, surface calibration, firmware updates.
- Windows only.
- The battery saver should make a charge last longer, but by how much has not been measured yet.
- Worked out from Synapse 4.0.896 with firmware 1.0.4 (Basilisk) and 2.1.0 (Viper). Other firmware may behave differently.

## Contributing

Changes, fixes and new mice are welcome. For a new mouse, please say which model and firmware you tested, and what you could not test.

## License and disclaimer

[MIT](LICENSE). Use it at your own risk.

RzLite is an independent project. It is not made, endorsed or supported by Razer Inc. Razer, Synapse, Chroma, Basilisk and Viper are
trademarks of their owner and are used here only to say what the program works with. No Razer files are included.

Written together with an AI coding agent (Claude).

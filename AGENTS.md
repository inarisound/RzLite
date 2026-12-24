# Notes for AI agents

RzLite is a small Windows program (C++17, Win32, GDI+) that sets up Razer mice over HID. This file is for agents that change the code.
To only *use* it, connect to its MCP server: [docs/MCP.md](docs/MCP.md).

## Goals, in this order

1. No bugs. Never leave a mouse without a left click or with half-written settings.
2. Next to no CPU use. No polling loops; threads wait for events. Nothing runs while nothing happens.
3. Settings are stored in the mouse, so they work without RzLite.

## Map

| File | Job |
|---|---|
| `src/hid` | finds devices, sends packets |
| `src/model` | the table of mice, settings, the `RzLite.ini` format |
| `src/session` | keeps one mouse in the wanted state: read, write what differs, verify, survive sleep and power loss. No Windows calls, so it can be tested |
| `src/effects` | draws lighting frames, `Dimmer` keeps colors true when dim |
| `src/engine` | background thread, lighting thread (`Lamps`, 25 frames per second), device changes |
| `src/activity`, `src/games` | notice a resting mouse, a game in front |
| `src/api`, `src/mcp` | tools for agents, JSON-RPC over stdio and a named pipe to the tray app |
| `src/ui` | the window |
| `src/synapse` | import from Synapse 4 |

## Rules

- Build and run `rzlite_tests` after every change (see README). Tests need no hardware. Do not loosen a test to make it pass.
- `RzLite.exe --demo` shows the window without touching a mouse. Use it for screenshots.
- Exit the running RzLite before replacing it or using `rzctl`; a second instance only opens the first one's window.
- With `rzctl`, read (`get`) before you write (`set`), write down the old value, and put it back after an experiment.
- Ask the owner before writing to a mouse that is not in the table. Never touch firmware update commands.
- Profile 1 is flash memory in the mouse, profile 0 is the live state. Do not write profile 1 in a loop.
- New settings need: a default that keeps old `RzLite.ini` files working, limits in `sanitize`, a round trip test, and the MCP tool.
- Say what was tested on real hardware and what was not.
- Never commit `RzLite.ini`, battery records or backups. They belong to the owner of the PC.

New mouse: [docs/ADDING_A_MOUSE.md](docs/ADDING_A_MOUSE.md). Packets: [docs/PROTOCOL.md](docs/PROTOCOL.md). Lighting: [docs/EFFECTS.md](docs/EFFECTS.md).

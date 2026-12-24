# Adding another mouse

RzLite knows two mice and ignores all others. Razer mice share the packet format in [PROTOCOL.md](PROTOCOL.md), but button ids,
lights and some commands differ. You need the real mouse; a guess from a data sheet is not enough.
An AI agent can do most of this with you: point it at this file and [AGENTS.md](../AGENTS.md).

## Before you start

- Exit Synapse and RzLite, so nobody else talks to the mouse.
- Keep a second mouse or the keyboard at hand. A wrong button command can take away the left click until you set it back.
- Read first, write later. `rzctl get` refuses to write.

## 1. Find the mouse

    build\Release\rzctl.exe list

Note the product id (`pid`) with the cable and with the receiver, and the interface (`mi`) that has a feature report of 91 bytes.
RzLite finds that interface by itself; `rzctl` wants it as a number.

## 2. Read what it answers

Numbers are hexadecimal: size, class, id, arguments. Replace `cd 0` with your pid and interface.

    build\Release\rzctl.exe get cd 0 2,0,84 2,7,80 2,7,83 50,4,86,1 2,0,8e,1 2,0,c0,1

| Command | Tells you |
|---|---|
| `2,0,84` | device mode |
| `2,7,80` | battery |
| `2,7,83` | sleep timer |
| `50,4,86,1` | DPI stages |
| `2,0,8e,1` or `2,0,c0,1` | polling rate: the one that works decides `highSpeedPolling` |
| `a,2,8c,1,<button>,0` | what a button does; try ids 01 to 7f to see which exist |
| `50,f,82,1,<zone>` | effect of a light zone; try 01 to 0f |

`timeout` means the mouse is asleep: move it and try again. `unsupported` means this mouse does not have that command.
Write the answers down. They are your way back.

## 3. Describe it

Add an entry to `models()` in [src/model.cpp](../src/model.cpp): key, name, both product ids, highest DPI, the flags, polling rates, buttons with their
factory function, and light zones. The flags are explained at `struct Model` in [src/model.h](../src/model.h).

For a mouse without lights leave the zones empty; most of the work is then done.

## 4. Lights

Effects that run inside the mouse only need the zones. Effects drawn by RzLite are made for the Basilisk's 13 LEDs. For another
number or order you have to change:

- `kLeds`, `ledLayout()` and `kCell` in `src/effects.*`: position and zone of every LED
- the frame packet in `Lamps::draw` in `src/engine.cpp`: it says "LED 0 to 12"
- `ledSpots()` in `src/ui.cpp`: where they glow in the picture

Today these are shared by all mice, so the first mouse with a different layout should move them into `Model`.

## 5. The picture

`src/ui.cpp` draws two shapes and picks one by `model().wheel`. Add an outline and the label positions for your mouse, or start with the closer one.

## 6. Test

- Run `rzlite_tests.exe`. It should still pass, and new rules deserve a test. `FakeMouse` in `tests/tests.cpp` stands in for the hardware.
- On the real mouse: change every setting, read it back, switch the mouse off and on, and read it again.
- Try cable and receiver, sleep and wake, and unplugging in the middle of a change.
- In your pull request, say what you tested and what you could not.

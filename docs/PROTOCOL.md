# Protocol notes

Sources: the JavaScript middleware Synapse 4 caches locally (`products/204/mw`, `products/229/mw`),
its log files, and queries against both mice
(Basilisk V3 Pro 35K and Viper V4 Pro). Other models may use other ids.

## Transport

HID feature report 0, 91 bytes (report id + 90 byte packet), on the only collection with a 91 byte
feature report: interface 0 on the Basilisk, interface 3 on the Viper. The handle needs no read or write access.

| Byte | Meaning |
|---|---|
| 0 | status: 0 new, 1 busy, 2 ok, 3 failed, 4 timeout (mouse asleep or off), 5 unsupported |
| 1 | transaction id, 0..30 |
| 5 | data size |
| 6 | command class |
| 7 | command id; bit 7 set = read |
| 8..87 | data |
| 88 | XOR of bytes 2..87 |

## Commands (size, class, id)

| Command | Data |
|---|---|
| 2,00,04 device mode | mode (0 onboard, 3 driver), 0 |
| 2,00,0E polling rate (Basilisk) | profile, period in ms |
| 2,00,40 polling rate (Viper) | profile, 8000 / Hz |
| 10,02,0C button | profile, button, layer, function, length, data[5] |
| 2,02,14 wheel mode | profile, 0 tactile / 1 free spin |
| 2,02,16 scroll acceleration | profile, on |
| 80,02,17 smart reel | profile, on |
| 38,04,06 DPI stages | profile, active, count, 5 x (number, X hi, X lo, Y hi, Y lo, 0, 0) |
| 7,04,85 current DPI | 0, X hi, X lo, Y hi, Y lo |
| 1,07,01 low power threshold | 0..255 |
| 2,07,03 sleep timer | seconds, big endian |
| 2,07,80 battery | 0, 0..255 |
| 2,07,84 charging | 0, state |
| 3,07,15 receiver LEDs (Viper) | 1 battery, 2 connection, 3 polling rate, for each LED |
| 6 or 9,0F,02 effect | profile, zone, effect, flags, speed, colors, RGB |
| 3,0F,04 brightness | profile, zone, 0..255 |
| 44,0F,03 frame | 0, 0, row 0, first 0, last 12, 13 x RGB; needs effect 8 on profile 0, zone 0 |

Profile 1 is stored in the mouse and active; writing it also changes the live state.
Profile 0 is the live state only: polling rate and effects written there are gone after a power cycle.
Zones: 1 wheel, 4 logo, 0A underglow. Effects: 0 off, 1 static, 2 breathing, 3 spectrum, 4 wave, 5 reactive,
8 frames from the PC (profile 0 only). 6, 7, 9, 10 and 14 are answered with "unsupported".
Effect flags: breathing 0 random / 1 / 2 colors; wave 1 forward, 2 reverse. Speed: wave 3C slow, 28, 14 fast; reactive 1 short to 3 long.
Frame order: 0 logo, 1 wheel, 2 to 12 underglow counter-clockwise from the front left.

Button replies echo the last *written* layer, not the requested one. Ignore that byte.
The length byte is whatever was last written, and can be shorter than the data (Synapse writes 1 for wheel tilt, which uses 3).
Use the length implied by the function instead.

## Button functions

0 off, 1 mouse button, 2 key (modifiers, HID usage), 6 DPI (1 up, 2 down, 5 hold + X,Y, 6 cycle up, 7 cycle down),
7 profile, 9 power, 10 media (consumer usage, big endian), 11 double click, 12 Hypershift, 13 turbo key,
14 turbo mouse button (button, period ms), 18 wheel mode.

## Events

Input report 5 on interface 1: `05 09 03 01` mouse connected, `05 09 02 01` mouse gone,
`05 31 level charging` battery, `05 02 Xhi Xlo Yhi Ylo` DPI changed, `05 39 mode` wheel mode changed.

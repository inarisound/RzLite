# Using RzLite from an AI agent

`RzLite.exe --mcp` is a Model Context Protocol server over stdin/stdout. It works with any client that can start a
local MCP server. In RzLite: Settings > *Copy agent setup*, then paste into the agent's MCP settings:

```json
{ "mcpServers": { "rzlite": { "command": "C:\\path\\to\\RzLite.exe", "args": ["--mcp"] } } }
```

The server passes requests to the tray app through a named pipe that only your Windows user can open, and starts the
tray app if needed. There is no network port. Turn it off with *Let AI agents control the mice* in Settings.

| Tool | Purpose |
|---|---|
| `get_status` | battery, connection, DPI, polling rate, profiles, lighting |
| `set_profile` | switch profile |
| `list_lighting`, `set_lighting` | effects, presets, colors, gradients, speed, brightness, fade-out and glow-up times |
| `save_preset`, `delete_preset` | manage lighting presets |
| `set_dpi` | sensitivity or the list of stages |
| `set_polling_rate` | fixed, or automatic for games |
| `get_buttons`, `set_button` | read and assign buttons |
| `set_power` | sleep timer, lights off at rest, dim while moving |
| `get_battery_history` | measured drain per profile with its settings, latest readings |

Requests that would leave the mouse without a left click are refused. Changes are saved like changes made in the window.

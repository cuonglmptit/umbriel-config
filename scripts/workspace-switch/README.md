# umbriel-ws-switch

Fast zero-dependency C helper (~1-3 ms) for **Umbriel WM** that automatically hides an open scratchpad (both with windows and empty) when you press the keybind of the **currently active workspace**, while keeping normal workspace switching untouched.

## Build

A prebuilt x86_64 Linux binary (`ws-switch`) is included, or compile it yourself:

    make

Or compile directly without `make`:

    gcc -O2 -Wall -Wextra ws-switch.c -o ws-switch

Optional install to `~/.local/bin`:

    make install

## Usage in Umbriel (`config.toml` / `keybinds.toml`)

    [keybinds]
    "Mod+1" = { action = "spawn /path/to/ws-switch --index 1", repeat = false }
    "Mod+2" = { action = "spawn /path/to/ws-switch --index 2", repeat = false }

### Options

- `--index <1-64>`: Switch to workspace by 1-based position.
- `--output <name>`: Target a specific output.
- `<name> [--create] [--pull]`: Switch to a named workspace.
- `--pad <name>`: Optional scratchpad name to toggle when an empty scratchpad is open. (If omitted, `ws-switch` automatically uses `default`, or detects your `[[scratchpad]]` name in `~/.config/umbriel/*.toml` when a single named scratchpad is configured.)

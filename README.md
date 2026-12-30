# ino

A thin wrapper around [`arduino-cli`](https://github.com/arduino/arduino-cli), run from inside a sketch directory.

```sh
cd blink
ino run    # compile, upload, open the serial monitor
```

- Remembers the board per sketch, in `sketch.yaml`.
- Finds the USB serial port when exactly one board is connected.
- Reads the monitor baud rate from `Serial.begin(...)`.
- Generates a `compile_commands.json` that `clangd` can use, including for `.ino` files.
- Builds a library's example sketches against that library rather than an installed copy.

## Requirements

- Python 3.7+ (standard library only)
- `arduino-cli` 1.x on your `PATH`, with the core for your board installed
- `clangd`, optional, for editor support

## Install

`ino` is a single executable script. Link it into a directory on your `PATH`:

```sh
git clone https://github.com/jharshman/ino.git
cd ino
mkdir -p ~/.local/bin
ln -s "$PWD/ino" ~/.local/bin/ino
```

If you haven't installed a core yet, do that with `arduino-cli`:

```sh
arduino-cli core update-index
arduino-cli core install arduino:avr
```

## Quick start

```sh
ino boards uno                 # find the board's FQBN
ino new blink arduino:avr:uno  # create a sketch for it
cd blink
ino run                        # flash, then monitor (Ctrl-C quits)
```

For an existing sketch, set the board once with `ino board <fqbn>`.

## Commands

| Command | Description |
| --- | --- |
| `ino boards [filter]` | List known boards and their FQBNs |
| `ino board [fqbn]` | Set this sketch's board, or print the current one |
| `ino ports` | List connected boards |
| `ino build` | Compile |
| `ino flash` | Compile and upload |
| `ino mon` | Open the serial monitor |
| `ino run` | Flash, then monitor |
| `ino lsp` | Regenerate `compile_commands.json` without a full build |
| `ino new <name> [fqbn]` | Create a sketch, optionally setting its board |

## Options

| Option | Description | Default |
| --- | --- | --- |
| `-b`, `--fqbn` | Board to use | `default_fqbn` in `sketch.yaml` |
| `-p`, `--port` | Serial port | The only connected USB board |
| `-s`, `--baud` | Monitor baud rate | From `Serial.begin(...)`, else 115200 |
| `-C`, `--dir` | Sketch directory | Current directory |

Baud detection only recognises a literal number. If your sketch calls `Serial.begin(BAUD)`, pass `-s`.

## Editor support

`build`, `flash`, `run` and `lsp` write `compile_commands.json` to the sketch directory, or to the library root if the sketch is inside a library. Any editor using `clangd` should pick it up. The file contains absolute paths, so add it to `.gitignore`.

`ino` rewrites the cross-compiler's commands into ones `clangd` accepts. Stock clang has no Xtensa target, so ESP32 and ESP8266 sketches are analysed as 32-bit RISC-V. This affects diagnostics only, not the firmware you build.

## Build files

Build output goes to `$XDG_CACHE_HOME/ino` (`~/.cache/ino` by default), with a separate directory per sketch and board. It is safe to delete.

## License

[MIT](LICENSE)

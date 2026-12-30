#!/usr/bin/env python3
"""ino - small front end to arduino-cli, run from inside a sketch directory.

  ino boards [filter]   list boards and their FQBNs
  ino board <fqbn>      set this sketch's board (stored in sketch.yaml)
  ino ports             list connected boards
  ino build             compile
  ino flash             compile and upload
  ino mon               serial monitor (baud read from Serial.begin; Ctrl-C quits)
  ino run               flash, then monitor
  ino lsp               regenerate compile_commands.json for clangd
  ino new <name> [fqbn] create a sketch

Options: -b FQBN, -p PORT, -s BAUD, -C SKETCH_DIR
build/flash/run refresh compile_commands.json too. A sketch inside a library
(e.g. examples/) is built against that library, not an installed copy.
"""
import argparse, hashlib, json, os, re, shlex, subprocess, sys, time
from pathlib import Path

CACHE = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache")) / "ino"


def die(msg):
    sys.exit(f"ino: {msg}")


def cli(*args):
    rc = subprocess.run(["arduino-cli", *map(str, args)]).returncode
    if rc:
        sys.exit(rc)


def cli_json(*args):
    r = subprocess.run(["arduino-cli", *map(str, args), "--json"], capture_output=True, text=True)
    if r.returncode:
        die(r.stderr.strip() or r.stdout.strip())
    return json.loads(r.stdout)


class Sketch:
    def __init__(self, path, fqbn=None):
        self.dir = Path(path).resolve()
        self.main = self.dir / f"{self.dir.name}.ino"
        if not self.main.exists():
            die(f"no sketch here: expected {self.main}")
        self._fqbn = fqbn
        self.library = next((p for p in self.dir.parents if (p / "library.properties").exists()), None)

    @property
    def fqbn(self):
        if not self._fqbn:
            y = self.dir / "sketch.yaml"
            m = re.search(r"^default_fqbn:\s*(\S+)", y.read_text(), re.M) if y.exists() else None
            if not m:
                die("no board set. Find one with `ino boards <filter>`, then `ino board <fqbn>`")
            self._fqbn = m[1].strip("\"'")
        return self._fqbn

    @property
    def build(self):
        tag = hashlib.sha1(f"{self.dir}|{self.fqbn}".encode()).hexdigest()[:10]
        return CACHE / f"{self.dir.name}-{tag}"

    def compile(self, *extra):
        lib = ["--library", self.library] if self.library else []
        cli("compile", "-b", self.fqbn, "--build-path", self.build, *lib, *extra, self.dir)

    def baud(self):
        for f in [self.main, *sorted(self.dir.glob("*.ino"))]:
            m = re.search(r"^\s*Serial\.begin\(\s*(\d+)", f.read_text(errors="replace"), re.M)
            if m:
                return m[1]
        return "115200"


def find_port(wait=0):
    end = time.time() + wait
    while True:
        ports = [p["port"]["address"] for p in cli_json("board", "list").get("detected_ports") or []
                 if p["port"].get("protocol") == "serial" and p["port"].get("properties", {}).get("vid")]
        if len(ports) == 1:
            return ports[0]
        if ports:
            die(f"several ports, choose one with -p: {', '.join(ports)}")
        if time.time() >= end:
            die("no board detected over USB (check for a charge-only cable)")
        time.sleep(0.5)


# --- compile_commands.json: turn GCC cross-compiler commands into ones clangd accepts

DROP = re.compile(r"-(mlongcalls|mtext-section-literals|mdisable-hardware-atomics|mfix-esp32.*|"
                  r"mmcu=.*|march=.*|mabi=.*|mtune=.*|mcpu=.*|mthumb|mfloat-abi=.*|mfpu=.*|specs=.*|"
                  r"fstrict-volatile-bitfields|fno-tree-switch-conversion|fno-jump-tables|"
                  r"freorder-blocks|fno-shrink-wrap|fno-fat-lto-objects|fuse-linker-plugin|flto.*|"
                  r"fno-malloc-dce|MMD|Werror.*|w)$")


def expand(args):
    for a in args:
        if a.startswith("@") and Path(a[1:]).is_file():
            yield from expand(shlex.split(Path(a[1:]).read_text()))
        else:
            yield a


_sys = {}


def compiler_info(cc, args):
    """System include dirs and predefined MCU macros, as reported by the real compiler."""
    key = (cc, tuple(a for a in args if a.startswith(("-mmcu", "-march", "-mabi", "-std"))), cc.endswith("g++"))
    if key not in _sys:
        lang = "c++" if key[2] else "c"
        r = subprocess.run([cc, *key[1], "-x", lang, "-E", "-dM", "-v", "/dev/null"], capture_output=True, text=True)
        block = re.search(r"search starts here:\n(?:.*?<\.\.\.> search starts here:\n)?(.*?)End of search", r.stderr, re.S)
        dirs = [os.path.normpath(l.strip()) for l in block[1].splitlines() if l.startswith(" ")] if block else []
        macros = dict(re.findall(r"^#define (__AVR\w*|__XTENSA\w*|__xtensa__) ?(.*)$", r.stdout, re.M))
        _sys[key] = dirs, macros
    return _sys[key]


def write_db(sk):
    src = sk.build / "compile_commands.json"
    if not src.exists():
        return
    copied, out = sk.build / "sketch", []
    for e in json.loads(src.read_text()):
        f, args = Path(e["file"]), list(expand(e["arguments"]))
        if f.suffix not in (".c", ".cpp", ".cc", ".cxx"):
            continue
        dirs, macros = compiler_info(args[0], args)
        avr = "avr" in Path(args[0]).name
        new, it = [args[0]], iter(args[1:])
        for a in it:
            if a == "-o":
                next(it, None)
            elif a != e["file"] and a != "-c" and not DROP.match(a):
                new.append(a)
        # Xtensa is not in stock clang; riscv32 has the same type sizes and newlib types.
        new.append("--target=avr" if avr else "--target=arm-none-eabi" if "arm-none" in args[0] else "--target=riscv32-esp-elf")
        new += ["-nostdinc"] + [x for d in dirs for x in ("-isystem", d)]
        new += [f"-D{k}={v}" for k, v in macros.items()]
        new += ["-ferror-limit=0", "-Wno-unknown-warning-option", "-Wno-unknown-attributes", "-Wno-ignored-attributes", "-Wno-writable-strings"]
        targets = [(f, [])]
        if f == copied / f"{sk.main.name}.cpp":
            targets = [(sk.main, ["-x", "c++", "-include", "Arduino.h"])]
            # arduino-cli concatenates extra tabs after the main .ino
            targets += [(t, ["-x", "c++", "-include", "Arduino.h", "-include", str(sk.main)])
                        for t in sorted(sk.dir.glob("*.ino")) if t != sk.main]
        elif copied in f.parents and (sk.dir / f.relative_to(copied)).exists():
            targets = [(sk.dir / f.relative_to(copied), [])]
        out += [{"directory": str(sk.dir), "file": str(t), "arguments": [*new, *pre, "-c", str(t)]} for t, pre in targets]
    dest = (sk.library or sk.dir) / "compile_commands.json"
    text = json.dumps(out, indent=1)
    if not dest.exists() or dest.read_text() != text:
        dest.write_text(text)


def main():
    ap = argparse.ArgumentParser(prog="ino", usage="ino <command> [options]", description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices="boards board ports build flash mon run lsp new".split(), metavar="command")
    ap.add_argument("args", nargs="*", help=argparse.SUPPRESS)
    ap.add_argument("-b", "--fqbn"), ap.add_argument("-p", "--port")
    ap.add_argument("-s", "--baud"), ap.add_argument("-C", "--dir", default=".")
    o = ap.parse_args()

    if o.cmd == "boards":
        return cli("board", "listall", *o.args)
    if o.cmd == "ports":
        return cli("board", "list")
    if o.cmd == "new":
        if not o.args:
            die("usage: ino new <name> [fqbn]")
        cli("sketch", "new", o.args[0])
        fqbn = o.fqbn or (o.args[1] if len(o.args) > 1 else None)
        return cli("board", "attach", "-b", fqbn, o.args[0]) if fqbn else None

    sk = Sketch(o.dir, o.fqbn)
    if o.cmd == "board":
        if not o.args:
            return print(sk.fqbn)
        return cli("board", "attach", "-b", o.args[0], sk.dir)
    if o.cmd == "lsp":
        sk.compile("--only-compilation-database")
        return write_db(sk)
    if o.cmd in ("flash", "run"):
        port = o.port or find_port()
    if o.cmd in ("build", "flash", "run"):
        sk.compile()
        write_db(sk)
    if o.cmd in ("flash", "run"):
        cli("upload", "-b", sk.fqbn, "-p", port, "--input-dir", sk.build, sk.dir)
    if o.cmd in ("mon", "run"):
        # native-USB boards drop off the bus and come back after a flash
        port = o.port or find_port(wait=10)
        cli("monitor", "-p", port, "-c", f"baudrate={o.baud or sk.baud()}")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(130)

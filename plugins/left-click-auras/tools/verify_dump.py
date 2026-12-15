#!/usr/bin/env python3
"""verify_dump: re-check every signature and layout Left Click Auras relies on against a D2R memory dump.

The dump is the running game image in memory layout (section file offsets = RVAs), as d2rAI-toolkit's
tools/dump_image.py writes it. The signatures are read from src/auras.cpp, so this checks what the plugin ships.
Run it after any D2R or D2RLoader update: every line must say "ok".

    python tools/verify_dump.py <dump.exe>

Exit status: 0 all checks passed, 1 a check failed, 2 usage error. Prints addresses only.
"""
from __future__ import annotations

import pathlib
import re
import struct
import sys

SOURCE = pathlib.Path(__file__).resolve().parent.parent / "src" / "auras.cpp"
TICK_SKIP = 0x16
# CALL offsets from the tick's entry, and from the reschedule site (auras.cpp ResolveServer)
TICK_CALLS = [0x5A, 0x6E, 0x7F, 0xA3, 0xD8, 0xF8, 0x11E, 0x164, 0x175, 0x184, 0x197, 0x1A6, 0x1BD]
REARM_CALLS = [0x29, 0xA5]
SELECT_BODY = bytes.fromhex("44894C24205541564157 4883EC40".replace(" ", ""))


def sections(image: bytes):
    pe = struct.unpack_from("<I", image, 0x3C)[0]
    count = struct.unpack_from("<H", image, pe + 6)[0]
    opt = struct.unpack_from("<H", image, pe + 20)[0]
    base = struct.unpack_from("<Q", image, pe + 24 + 24)[0]
    out = []
    for i in range(count):
        h = pe + 24 + opt + 40 * i
        vsize, va = struct.unpack_from("<II", image, h + 8)
        flags = struct.unpack_from("<I", image, h + 36)[0]
        out.append((va, vsize, bool(flags & 0x20000000)))
    return base, out


def regex(pattern: str) -> re.Pattern[bytes]:
    return re.compile(b"".join(b"." if t == "??" else re.escape(bytes([int(t, 16)])) for t in pattern.split()), re.S)


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    image = pathlib.Path(sys.argv[1]).read_bytes()
    base, secs = sections(image)
    code = [(va, va + size) for va, size, x in secs if x]
    src = SOURCE.read_text(encoding="utf-8")
    sites = dict(re.findall(r'Site g_(\w+) \{"[^"]*", "([^"]*)"', src))
    usable_bytes = re.search(r'UsableBytes = "([^"]*)"', src).group(1)
    failed = 0

    def check(ok: bool, what: str) -> None:
        nonlocal failed
        failed += not ok
        print(f"{'ok  ' if ok else 'FAIL'} {what}")

    def in_code(rva: int) -> bool:
        return any(a <= rva < b for a, b in code)

    def call(rva: int) -> int:
        return rva + 5 + struct.unpack_from("<i", image, rva + 1)[0] if image[rva] == 0xE8 else -1

    found = {}
    for name, pattern in sites.items():
        rx = regex(pattern)
        hits = [m.start() for a, b in code for m in rx.finditer(image, a, b)]
        check(len(hits) == 1, f"{name}: {len(hits)} match(es)" + (f" at {hits[0]:#x}" if hits else ""))
        found[name] = hits[0] if len(hits) == 1 else None

    tick, rearm, select, click = (found.get(k) for k in ("tick", "rearm", "select", "click"))
    if tick is not None:
        entry = tick - TICK_SKIP
        for off in TICK_CALLS:
            check(in_code(call(entry + off)), f"tick +{off:#x} calls code ({call(entry + off):#x})")
        mask = entry + 0x94 + 6 + struct.unpack_from("<i", image, entry + 0x94 + 2)[0]
        check(any(va <= mask < va + s for va, s, _ in secs), f"aura mask byte at {mask:#x}")
        handler = base + entry
        slots = []
        for va, size, x in secs:
            if x:
                continue
            for at in range(va, va + size - 15, 8):
                if struct.unpack_from("<Q", image, at)[0] == handler and in_code(struct.unpack_from("<Q", image, at + 8)[0] - base):
                    slots.append(at)
        check(len(slots) == 2, f"event 8 slots holding the tick: {[hex(s) for s in slots]} (expected 2)")
    if rearm is not None:
        for off in REARM_CALLS:
            check(in_code(call(rearm + off)), f"reschedule +{off:#x} calls code ({call(rearm + off):#x})")
    if select is not None:
        # Optional: the fallback when the entry is refused; another plugin (better-auras) may own the body
        body = image[select + 10:select + 10 + len(SELECT_BODY)] == SELECT_BODY
        print(f"info skill select body fallback {'available' if body else 'taken by another hook (the entry hook does not need it)'}")
    if click is not None:
        usable = call(click + 0x50)
        check(in_code(usable) and regex(usable_bytes).match(image, usable) is not None, f"world click's usable check at {usable:#x}")
    if (client := found.get("client")) is not None:
        for offset, name in ((0x1B, "LocalSlotBytes"), (0x22, "ClientUnitBytes")):
            target = call(client + offset)
            pattern = re.search(rf'{name} = "([^"]*)"', src).group(1)
            check(in_code(target) and regex(pattern).match(image, target) is not None, f"client {name} target at {target:#x}")
    print("all checks passed" if failed == 0 else f"{failed} check(s) failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

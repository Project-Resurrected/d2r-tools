# Local chat: show a line without a packet

Build: D2R 3.4.0 build 95032 under D2RLoader 1.4.0-beta, image stamp `0x69a774a9` (D2RCore stamp `0x6b0f6e5b`).
Evidence: the in-memory dump `D2RLoader_69a774a9_dump.exe` (file offset = RVA), read with a byte scan and capstone, and
one run in game with a throwaway plugin. Date: 2026-12-22. Consumer: PD2R's `core-ui`, part `whisper` (account
whispers). It calls both functions and hooks neither.

Use this only for a line that arrives outside a chat command. `ChatCommandService::reply` covers the rest, but it is
refused outside a chat callback (result 2), and in this test its line did not appear on screen although it returned
success. The cause was not looked into.

## Addresses

| RVA | Signature | Contract | Evidence | Guard / failure |
|---|---|---|---|---|
| `0x8617d0` ChatPush | `57 41 55 41 57 49 8D AB 08 FD FF FF 48 81 EC C8 03 00 00`, 14 bytes past the entry (1 match) | `uint64 (store, const Str* text, u32 colour, u8 quick, Channel*, Opt* account, Opt* character, Opt* epoch, Opt* report, u8 flag)`: appends one line to the client's chat | the body below; D2RCore calls it at `D2RCore+0x479252`, `+0x47943e` and `+0xa18ff6` for its own lines | not one match, or not a `.pdata` function start: chat off, logged |
| `0x85e5c0` ChatStore | call at +8 of `48 8B CB E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? C6 80 ?? ?? ?? ?? 01 EB ?? 48 8D 4D ?? 48 C7 45` (1 match, `0x8f1e1e`; the call is at `0x8f1e26`) | `void* ()`: the one chat store, built on first use (thread-safe static). Never null | the function body; 85 direct callers | as above |
| store `+0xc3af0` | the last field of the same signature, at +15 | byte, 1: the chat list shows every channel; 0: only the channel at `+0xc3ac0` | read before the filtered ring in ChatPush (`0x861b32`) and by the chat panel | read from the code, not fixed |

**Do not anchor at the entry of ChatPush.** PD2R's core-rules hooks it. With core-rules loaded the entry reads
`E9 C0 ED 77 FF` instead of `4C 8B DC 45 88`, and a signature from the entry matches nothing. The bytes after the
first five are unchanged there. The signature starts at 14 because a loader hook can be that long.

**Do not sign ChatStore by its own code.** It is a compiler-made static getter, and its pattern
matches 40 functions even at 42 bytes:
`48 83 EC 28 65 48 8B 04 25 58 00 00 00 8B 0D ?? ?? ?? ?? BA 6C 12 00 00 48 8B 0C C8 8B 04 0A 39 05 ?? ?? ?? ?? 7F 0C 48 8D 05`.
Find it through the call site.

There is no direct `call` to ChatPush left in the dump's `.text`: under this loader the game's own chat goes through
D2RCore, which calls it by pointer.

## Structures

```cpp
struct Str {            // D2R's string
    const char* data;
    uint64_t size;
    uint64_t capacity;  // top bit set: the buffer is not owned, so the game never frees it
    char inlined[16];
};
struct Channel { uint64_t kind; Str name; };   // kind 4 with an empty name: D2RCore's local player lines
struct Opt { uint64_t value; uint8_t present; };   // 16 bytes; all zero is "absent"
```

- `text`: UTF-8. The game copies it, so it only has to live for the call. An empty text returns at once.
- `colour`: D2R's text colours. Seen in game: 0 white, 1 red, 2 the green of system lines, 3 blue, 4 gold,
  5 grey, 6 black (unreadable), 7 tan, 8 orange, 9 yellow.
- `quick`: 0. `flag`: 0. A non-zero `quick` rewrites the channel and is the quick-chat path.
- `Channel`: the game frees `name` unless the top bit of its capacity is set, so pass a borrowed empty string.
- The return value is not a success flag (D2RCore turns 0 into 1).

## What a push does

It drops expired entries, then builds an entry in up to three rings: every line, the lines with `quick` set, and the
filtered list on screen. The third is skipped when `+0xc3af0` is 0 and the line's channel is not the selected one
(kind 9 always shows). D2RCore sets that byte to 1 before each of its own pushes. A caller that does not can lose the
line when the player has picked a channel. Setting it moves the player's chat back to "all".

## Call rules

- **Thread:** the UI thread, by `ThreadService::runOnUiThread`. A push from the chat command callback also worked.
- **When:** in a game. Pushing from the menu was not tested.
- **Cost:** 19 to 169 us a line. No packet: the host and other players see nothing, and a TCP/IP guest can do it.
- **Length:** long text wraps. PD2R cuts lines at 280 bytes on a character boundary; the real limit was not looked for.
- **Player text:** `U+00FF` + `c` (D2R's colour code) stayed plain text in the test. PD2R replaces `U+00FF` anyway.
- **Coexistence:** core-rules' `chatrows` part hooks ChatPush and passes calls from other code through.

## Slash commands

`registerCommand` returns `Success` even when one of the game's own commands has the name, and the game's command then
wins without a word. `/w` and `/r` are aliases in `data/global/commands/whisper.json` and `reply.json`. A mod that
ships the two files without those aliases gets both. The files do not change the TCP/IP setup checksum: a guest with
them joined a host without them.

## Validation

- Dump: both signatures match once; the store offset reads `0xc3af0`; the same with core-rules' five hook bytes written
  over the entry (`plugin/tests/whisper_check.cpp` in pd2-resurrected).
- In game (throwaway plugin): host and TCP/IP guest without PD2R, and PD2R's plugins in single player, HD and legacy
  graphics. Accents, Korean, Japanese and Cyrillic showed.
- Not tested: the shipped `core-ui` part in game, PD2R's plugins as a TCP/IP guest, controller play, D2RLoader 1.4.2-beta.

Reproduce the counts: scan the dump's executable sections for each signature above; follow the `E8` at match + 8.

# D2R Gold Pickit

A tiny D2RLoader plugin that picks up **gold only** while you play.

This is not D2R Pickit and not a replacement for it. There are no item rules, no
item picker, no potions, no containers, no teleport pickup, and no configuration
file. The plugin has one job: collect gold near the player.

## What it does

- Scans for ground gold every 100 ms while a game is active.
- Picks every reachable gold pile within 4 native distance units, nearest first.
- Uses native pickup, so stacking, carry cap, collision and placement rules stay
  unchanged.
- Ignores the game's `/nopickup` command and Auto Pickup Gold setting.
- Skips a failed pickup for one second before trying that player again.
- Resets state when the session ends.

Gold is collected while walking, standing, or fighting. There is no keybind and
no in-game settings panel.

## Requirements

- Windows x64.
- D2RLoader 1.4.0-beta or newer.
- Tested with D2R 3.4.95041. Other builds must pass the plugin's native
  compatibility checks.

## Install

Copy the DLL into one D2RLoader scope:

```text
<game>/d2rloader/plugins/d2rl-auto-pickup-gold.dll
```

or for a mod:

```text
<game>/mods/<mod>/d2rloader/plugins/d2rl-auto-pickup-gold.dll
```

Keep only one copy installed. No TOML or other configuration is needed. Restart
the game after installing or replacing the DLL.

Plugin ID: `gold-pickit`  
Log: `d2rloader/logs/gold-pickit.log`  
Console command: `gold-pickup`

## Build

```bat
build.cmd
```

Or with an existing Visual Studio environment:

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Output:

```text
build/Release/d2rl-auto-pickup-gold.dll
```

## How it works

The plugin asks D2RLoader for the thread and lifecycle services. After
`LocalPlayerReady`, a small worker queues a game-thread scan every 100 ms. The
scan reads the local game pointer, resolves the local player, walks the
neighboring rooms, collects nearby `gld` items nearest first, and calls the game's native
pickup entry.

This avoids patching the packet/action table, which changed in D2RLoader 1.4.
It also avoids touching stat readers, so D2RLoader's stat service and other
plugins can own those functions.

## Credits and license

MIT licensed. See `LICENSE` and `THIRD_PARTY_NOTICES.md`.

The native pickup and unit-access contracts are adapted from RuffnecKk Auto
Pickup, and this project started from
[D2R Pickit](https://github.com/atsay714/D2R-Pickit) by atsay714. Only the
gold-pickup path was kept; all item, UI, potion, container, rule and
configuration code was removed.

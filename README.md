# VODKA-CarPacks

Car packs for a stock VODKA, as a mod. No changes to vodka.exe, and the
game's files on disk are never touched.

## Install

> **This is a loader, not a converter.** You can't drop in any car model: it
> only loads car packs that were already built for the game, as a `patches.txt`
> plus replacement files the exact size of the game's own. Each pack replaces an
> existing car. For an example of a ready-made pack, see Zelbrad's
> [VIda-R34](https://github.com/Zelbrad/VIda-R34) (an R34 on the '90 Elegy).

1. Put VODKA-CarPacks.dll in the "mods" folder beside vodka.exe (make the
   folder if it isn't there).
2. Put each car pack in its own folder under "cars" beside vodka.exe:
   - `cars\<pack name>\patches.txt`
   - `cars\<pack name>\` ...the files patches.txt lists
3. Start the game as usual.

To turn a pack off, rename its folder so it starts with _ or -
(for example "_STI7-Sultan"). To turn the whole thing off, delete the DLL.

What it writes: VODKA-CarPacks.log next to the DLL (which packs it read,
and the first reads it replaced).

## patches.txt
One read per line, tab-separated (the same format as VIda LARP's
LARP_RPF_PATCH and Vertex's built-in loader):

    <archive>	<offset in hex>	<size in bytes>	<replacement file>
    levels.rpf	0x1131b2a010	917504	car\sultan_lo_cpu0_sti.bin

- archive: the end of the archive's file name (levels.rpf).
- offset/size: the read the game makes. For a compressed read, the size is
  the size once decompressed.
- replacement file: relative to the pack's folder (or a full path). It must
  be exactly `<size>` bytes; if not, the original bytes are used and the log
  says so.
- Lines starting with # are comments.

## How it works
VODKA emulates the console's DirectStorage. Once the game is loaded, the mod
finds VODKA's DStorageGetFactory through the game's own import table and
swaps the "enqueue request" method that every DirectStorage queue shares for
its own. A file read that a manifest lists is turned into a read from memory
(the replacement bytes); everything else goes through unchanged.

If a future VODKA changes its DirectStorage emulation, the log says what it
couldn't find and the mod does nothing.

## Credits and license
The manifest format and matching come from VIda LARP 1.3's car loader by
Zelbrad (GPL-3.0, github.com/Zelbrad/VIda-R34). VODKA is GPL-3.0.
This mod is GPL-3.0-or-later; its source is src\carpacks.c.

## Building

Run `build.cmd` (MSVC, Visual Studio 2022 with "Desktop development with C++"). Output: `VODKA-CarPacks.dll`.

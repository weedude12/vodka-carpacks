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
2. Get a car pack and unzip it into a folder named "cars" beside vodka.exe, so
   that each pack has its own folder with its `patches.txt` directly inside:

   ```
   vodka.exe
   mods\VODKA-CarPacks.dll
   cars\VIda-R34\patches.txt
   cars\VIda-R34\car\...        (the pack's files)
   ```
3. Start the game as usual and spawn (or find) the car the pack replaces.

## Where do I get car packs?

You don't write `patches.txt` yourself: **it comes with the pack**, together
with the files it lists. A pack maker builds both for one game version (1.0.2.1).

- **VIda-R34** by Zelbrad: a Nissan Skyline GT-R R34 in place of the '90 Elegy.
  On its [Releases page](https://github.com/Zelbrad/VIda-R34/releases), download
  **`VIda-R34-1.0.zip`** (the car alone) and unzip it into `cars\` as above.
  (`VIda-LARP-R34-1.0.zip` is a whole VIda LARP build with the car; you don't
  need it for this mod.)
- Packs made for VIda LARP's `LARP_RPF_PATCH` or Vertex's car loader use the
  same format and work here too.

Making your own pack is a modding job, not a setting: the new car has to be
fitted to an existing car's skeleton and packed into files the exact size of
that car's own. Zelbrad's
[GTA6_VEHICLE_MODDING_GUIDE.md](https://github.com/Zelbrad/VIda-R34/blob/main/GTA6_VEHICLE_MODDING_GUIDE.md)
and the tools in that repo are the starting point.

To turn a pack off, rename its folder so it starts with _ or -
(for example "_STI7-Sultan"). To turn the whole thing off, delete the DLL.

What it writes: VODKA-CarPacks.log next to the DLL (which packs it read,
and the first reads it replaced).

## patches.txt (for pack makers)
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

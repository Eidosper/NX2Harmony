# Breath of the Wild backend — installation

[中文](INSTALL.md) · English

Use NX2Harmony at the repository root (desktop app or `python nx2h.py build`): pick the folder holding your game files in the Library page; it scans recursively for NSP/NSZ/XCI/XCZ/NUP containers and unpacked folders, then prepares, builds, signs, installs and pushes the data. Full environment requirements are in [docs/install.md](../../../docs/install.md).

## Input

An already unpacked 1.9.0 dump: `exefs/` (`main`, `sdk`, `subsdk0`, `rtld`) + `romfs/` with the update merged (`System/Version.txt` = `1.9.0`); DLC `aoc1/` and `aoc2/` beside them. No `prod.keys` or shared system fonts are needed (fonts live in the game's own RomFS). BotW builds from the unpacked folder for now; a container alone is listed by the scanner and reported as needing an unpacked dump.

## Manual pipeline

From `backends/BOTW/`:

```powershell
python -I native-harmonyos/prepare_botw.py --dir <unpacked dump> --only pack
python -I native-harmonyos/prepare_botw.py --dir <unpacked dump> --only rewrite
python -I native-harmonyos/prepare_botw.py --dir <unpacked dump> --only guest
python -I native-harmonyos/prepare_botw.py --dir <unpacked dump> --only seed
python -I native-harmonyos/build_ohos.py --gpu vk --version botw --guest prepared/botw-1.9.0/guest
```

Requirements: Docker Desktop, DevEco Studio / HarmonyOS SDK, hdc, Python 3.9+, the pinned `totk-android` checkout (`python native-harmonyos/upstream.py`), and ~15 GB free for `prepared/botw-1.9.0/`.

## Settings and known issues

- Settings → Display → Transparent water (default on) stops fragment shader `753d0169` from writing colour attachment c1, making water see-through. Turn it off for the previous behaviour.
- The default B0 fog/lighting baseline is kept (reverse depth comparison for `R.atm_pass`, narrow pass barrier, etc.); changing these can bring back flickering fog, an over-bright scene or black water. See [notes/](notes/README.md) for the investigation record.
- Water is currently clear at all distances and surface reflection still needs tuning; avoid fixes that sacrifice TBDR efficiency (full-screen discard, forced `gl_FragDepth`, late-Z).
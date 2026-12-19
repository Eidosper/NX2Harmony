# Colour LUTs

The three `.cube` files here are the ones the PC build (Savage Wind) offers under Options > Colour > LUT, copied
unchanged. Each was released by its uploader on [FreshLUTs](https://freshluts.com) under
[CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) (free for commercial use, no attribution required), so
they can be shipped with the app; the provenance below is kept as a record, not as an obligation.

| File | FreshLUTs | Name there | Uploaded by | Size |
|---|---|---|---|---|
| `Savage_Wind.cube` | <https://freshluts.com/luts/219> | CINEMA 3 | Andy | 16³ |
| `Dormant.cube` | <https://freshluts.com/luts/217> | CARIBE | Andy | 16³ |
| `Ember.cube` | <https://freshluts.com/luts/107> | powerful cold | sagi hershkovich | 33³ |

All three expect Rec. 709 input, which is what BotW's picture is. They were picked by eye on the Great Plateau (day and
evening); at full strength Savage Wind draws a hard arc in the bright daytime sky around the sun, which is why the
default strength is 50%.

They are pushed to `<files>/android/lut/` (nx2h/backends/botw_v1114112.py push_list). The runtime reads that folder at
start, so a player can drop their own `.cube` there and it shows up in the settings list by file name (underscores
shown as spaces) — nothing needs rebuilding.

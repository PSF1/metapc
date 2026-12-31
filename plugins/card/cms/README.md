# Creative Music System / Game Blaster (C card plugin)

This plugin runs the Creative Music System, later sold as the Game Blaster, in
place of MetaPC's built-in code (`src/sound/sound_cms.c`). MetaPC compiles it
with TinyCC (libtcc) when a machine with the card starts; nothing has to be
built by hand. Edit `cms.c` and restart the machine to try a change. Set
`enabled = 0` in `plugin.ini` to go back to the built-in code.

The card and its registers are described at the top of `cms.c`; how card
plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/sound/sound_cms.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what it does: `test-card diff cms` (`tests/card`) runs random
programs on both and compares every value read and every sample played. The
functions are `static`, and `metapc_card_device()` gives MetaPC the card's
`device_t`.

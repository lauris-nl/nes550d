NES 550D
========

:Author: Magic Lantern contributors
:License: GPL-2.0
:Summary: Experimental NES module shell for Canon EOS 550D firmware 1.0.9.

Place legally obtained iNES ROM files in ``ML/NES/``. The module lists at
most 32 ``.nes`` files alphabetically. It contains no ROMs or commercial game
data. ``Auto`` selects the first valid file. The selection and other options
are persistent.

``Games > NES > Start NES`` runs compatible Mapper 0/NROM, Mapper 1/MMC1 and
Mapper 4/MMC3 games. Its centered
512x480 plane maps every 256x240 NES pixel to an exact 2x2 display block.
The built-in core implements the official 6502 instruction set, PRG/CHR bank
switching for its supported mappers, CHR-ROM/CHR-RAM background and 8x8/8x16
sprite rendering, controller input, OAM DMA, and basic pulse, triangle, noise
and DMC audio at 48 kHz. Timing and APU behavior remain experimental and are
not yet cycle accurate.

Controls
--------

* Arrows: D-pad
* SET: A
* PLAY: B
* DISP: Select
* MENU: Start
* Q: exit

Compatibility
-------------

iNES Mapper 0 (NROM-128/NROM-256), Mapper 1/MMC1 and Mapper 4/MMC3 are
accepted. MMC3 scanline IRQ timing is approximate. Other mappers are rejected
with a clear message. PAL timing, save states and battery-backed persistence
are not implemented yet.

Debug logging
-------------

``Debug logging`` is persistent and defaults to ``OFF``. When enabled, session
messages go to ``ML/LOGS/NES550D.LOG`` and buffered raw input events are
written to ``ML/LOGS/NESRAW.LOG`` after the session. Button callbacks never
perform card I/O. ``Clear NES logs`` removes only ``ML/LOGS/NES*.LOG`` and
never removes ROMs or configuration.

Performance diagnostics
-----------------------

Each session starts a fresh structured emulator log containing the selected
ROM and iNES header, configuration, lifecycle checkpoints, early and periodic
frame progress, CPU/PPU/display/audio performance, raw-event overflow counts,
core errors and shutdown state. This mirrors Doom's diagnostic workflow while
keeping all storage access outside input and audio callbacks.

This experimental module supports only ``550D.109``. Back up the SD card
before installing experimental software.

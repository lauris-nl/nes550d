# NES550D follow-up work

- Complete 6502 cycle/page-cross timing and validate all official opcodes.
- Make the PPU scanline/cycle accurate, including scrolling and sprite flags.
- Replace the POC mid-frame sprite-zero assertion with pixel-accurate hit timing.
- Complete APU envelopes, length counters, sweep, frame counter and DMC.
- Generate APU samples on the emulated CPU timeline into a lock-free PCM ring;
  the camera DMA callback must only consume samples and must never advance the
  emulated APU or stall the CPU.
- Add explicit NTSC/PAL region selection and matching CPU, frame and APU rates;
  legacy iNES region bytes are not reliable enough for silent auto-selection.
- Replace the Mapper 4/MMC3 scanline approximation with PPU A12 edge filtering
  and validate IRQ timing with dedicated, legally redistributable test ROMs.
- Expand Mapper 0/NROM validation with established CPU/PPU test ROMs.
- Complete MMC1 CHR-ROM 4/8 KiB banking and consecutive-write suppression.
- Perform a real Bomberman test using a legally supplied cartridge dump; do
  not distribute or commit the ROM.
- Add versioned, ROM-identified save states with robust validation.
- Select an emulator core only after licensing review; any later imported core
  must have a GPL-compatible license and retain all required notices/source.
- Keep all Canon/Magic Lantern services outside the portable emulator core.

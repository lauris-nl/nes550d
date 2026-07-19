# NES550D release checklist

- Build only for Magic Lantern target `550D.109` / Canon firmware 1.0.9.
- Run `make clean` followed by `make -j"$(nproc)"`.
- Verify `build/nes.mo` and record its size and SHA-256.
- Verify every undefined module dependency exists in `550D_109.sym`.
- Run the host smoke test for supported Mapper 0, Mapper 1 and Mapper 4 ROMs.
- Confirm all exported C symbols use the `nes550d_` prefix.
- Package source, documentation and `nes.mo`; exclude `build/`, local logs,
  configuration files, ROM archives and every `.nes` file.
- Do not distribute the local freeware/test ROM collection with the module.
- Keep debug logging disabled by default for release testing.
- Test start, Q exit, camera display/palette restoration and audio restoration
  on a physical 550D.109 before publishing.

Known POC limitations: CPU/PPU/APU timing is not cycle accurate, PAL timing is
not implemented, MMC1 CHR-ROM support is incomplete, MMC3 IRQ timing uses a
visible-scanline approximation, and save states/battery-backed persistence are
not implemented.

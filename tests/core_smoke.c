#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../nes_core.h"

int main(int argc, char **argv)
{
    FILE *file;
    uint8_t *rom;
    long size;
    unsigned int frame;
    unsigned int start_frames = 10;
    enum nes550d_button test_button = NES550D_BUTTON_START;
    unsigned int checksum = 2166136261u;
    unsigned int colors = 0;
    uint64_t color_mask = 0;
    const uint8_t *pixels;
    struct nes550d_core_options options = { 0, 1 };

    if (argc < 2 || argc > 5) return 2;
    if (argc >= 3) start_frames = (unsigned int)strtoul(argv[2], 0, 10);
    if (argc == 5) test_button = (enum nes550d_button)strtoul(argv[4], 0, 10);
    file = fopen(argv[1], "rb");
    if (!file) return 3;
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    rom = malloc((size_t)size);
    if (!rom || fread(rom, 1, (size_t)size, file) != (size_t)size) return 4;
    fclose(file);
    if (nes550d_core_init(rom, (unsigned int)size, &options) != 0)
    {
        fprintf(stderr, "%s\n", nes550d_core_error());
        return 5;
    }
    free(rom);
    for (frame = 0; frame < 5000; frame++)
    {
        if (start_frames && frame == 300)
            nes550d_core_set_button(test_button, 1);
        if (start_frames && frame == 300 + start_frames)
            nes550d_core_set_button(test_button, 0);
        nes550d_core_run_frame();
        if (frame >= 298 && frame <= 312 && start_frames)
            printf("frame=%u pc=%04x ret=%04x outer=%04x ctrl=%02x in=%02x timer=%02x mode=%02x sub=%02x\n",
                frame, nes550d_core_debug_pc(),
                nes550d_core_debug_return_address(),
                nes550d_core_debug_outer_return_address(),
                nes550d_core_debug_ppu_ctrl(),
                nes550d_core_debug_ram(0x12),
                nes550d_core_debug_ram(0xb5), nes550d_core_debug_ram(0x59),
                nes550d_core_debug_ram(0x68));
        if (nes550d_core_error())
        {
            fprintf(stderr, "frame %u: %s\n", frame, nes550d_core_error());
            return 6;
        }
    }
    pixels = nes550d_core_framebuffer();
    if (argc >= 4)
    {
        FILE *image = fopen(argv[3], "wb");
        unsigned int pixel;
        if (!image) return 8;
        fprintf(image, "P5\n256 240\n255\n");
        for (pixel = 0; pixel < 256u * 240u; pixel++)
            fputc((pixels[pixel] & 63) * 4, image);
        fclose(image);
    }
    for (frame = 0; frame < 256u * 240u; frame++)
    {
        checksum ^= pixels[frame];
        checksum *= 16777619u;
        color_mask |= (uint64_t)1 << (pixels[frame] & 63);
    }
    while (color_mask) { colors += color_mask & 1; color_mask >>= 1; }
    printf("frames=5000 colors=%u framebuffer_fnv1a=%08x "
           "reads=%u latches=%u last=0x%02x observed=0x%02x state=%08x "
           "start_checks=%u\n",
           colors, checksum,
           nes550d_core_controller_reads(),
           nes550d_core_controller_latches(),
           nes550d_core_last_latched_buttons(),
           nes550d_core_observed_buttons(), nes550d_core_state_checksum(),
           nes550d_core_debug_start_checks());
    printf("pc=%04x ppuctrl=%02x scroll=%04x frame_scroll=%04x split=%u "
           "sync0b=%02x mode59=%02x mode68=%02x input12=%02x timerb5=%02x\n",
           nes550d_core_debug_pc(), nes550d_core_debug_ppu_ctrl(),
           nes550d_core_debug_ppu_scroll(),
           nes550d_core_debug_frame_scroll(),
           nes550d_core_debug_mmc3_split(),
           nes550d_core_debug_ram(0x0b),
           nes550d_core_debug_ram(0x59),
           nes550d_core_debug_ram(0x68), nes550d_core_debug_ram(0x12),
           nes550d_core_debug_ram(0xb5));
    if (colors < 2) return 7;
    nes550d_core_shutdown();
    return 0;
}

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "nes_core.h"

#define F_C 0x01
#define F_Z 0x02
#define F_I 0x04
#define F_D 0x08
#define F_B 0x10
#define F_U 0x20
#define F_V 0x40
#define F_N 0x80

struct nes550d_cpu
{
    uint16_t pc;
    uint8_t a, x, y, s, p;
};

struct nes550d_apu_pulse
{
    uint8_t control;
    uint8_t sweep, sweep_divider, sweep_reload;
    uint16_t timer;
    uint8_t length;
    uint8_t envelope, envelope_divider, envelope_start;
    uint32_t phase;
};

struct nes550d_state
{
    struct nes550d_cpu cpu;
    uint8_t ram[0x800];
    uint8_t prg_ram[0x2000];
    uint8_t prg[0x40000];
    uint8_t chr[0x20000];
    uint8_t nametable[0x800];
    uint8_t palette[32];
    uint8_t oam[256];
    uint8_t framebuffer[256 * 240];
    uint8_t background_frame[256 * 240];
    uint8_t background_opaque[256 * 240];
    unsigned int prg_size, chr_size;
    int chr_ram;
    uint8_t mapper, mirroring;
    uint8_t mmc1_shift, mmc1_control, mmc1_chr0, mmc1_chr1, mmc1_prg;
    uint8_t mmc3_select, mmc3_bank[8];
    uint32_t mmc3_prg_base[4], mmc3_chr_base[8];
    uint8_t mmc3_irq_latch, mmc3_irq_counter, mmc3_irq_reload;
    uint8_t mmc3_irq_enabled, mmc3_irq_pending, mmc3_prg_ram_enabled;
    uint8_t mmc3_split_scanline;
    uint8_t frame_ppu_ctrl, frame_scroll_x, frame_scroll_y;
    uint8_t line_ppu_ctrl[240], line_scroll_x[240], line_scroll_y[240];
    uint32_t line_chr_base[240][8];
    uint8_t ppu_ctrl, ppu_mask, ppu_status, oam_addr;
    uint16_t vram_addr, temp_addr;
    uint8_t fine_x, scroll_x, scroll_y, write_toggle, read_buffer;
    uint8_t buttons, controller_shift, controller_strobe;
    uint32_t controller_reads, controller_latches;
    uint8_t last_latched_buttons;
    uint8_t observed_buttons;
    struct nes550d_apu_pulse pulse[2];
    uint16_t triangle_timer;
    uint8_t triangle_control, triangle_length, triangle_linear;
    uint8_t triangle_reload;
    uint16_t noise_period;
    uint8_t noise_control, noise_length, noise_mode;
    uint8_t noise_envelope, noise_envelope_divider, noise_envelope_start;
    uint32_t triangle_phase, noise_phase;
    uint16_t noise_lfsr;
    uint8_t apu_enable;
    uint8_t apu_frame_control;
    uint32_t apu_cpu_cycles;
    uint8_t apu_sequence_step;
    int32_t audio_previous_input, audio_highpass, audio_lowpass;
    uint8_t dmc_control, dmc_output, dmc_shift, dmc_bits;
    uint16_t dmc_sample_address, dmc_sample_length;
    uint16_t dmc_address, dmc_bytes_remaining;
    uint32_t dmc_phase;
    uint8_t background_dirty;
    uint32_t debug_start_checks;
    int active;
};

static struct nes550d_state n;
static const char *core_error_text;
static int cpu_idle_until_vblank;
static int cpu_stall_cycles;

static uint8_t cpu_read(uint16_t address);
static void cpu_write(uint16_t address, uint8_t value);
static void apu_clock_quarter(void);
static void apu_clock_half(void);

static void set_nz(uint8_t value)
{
    n.cpu.p = (n.cpu.p & ~(F_N | F_Z)) |
              (value == 0 ? F_Z : 0) | (value & F_N);
}

static void push(uint8_t value)
{
    cpu_write((uint16_t)(0x100 | n.cpu.s--), value);
}

static uint8_t pull(void)
{
    return cpu_read((uint16_t)(0x100 | ++n.cpu.s));
}

static uint8_t fetch8(void)
{
    return cpu_read(n.cpu.pc++);
}

static uint16_t fetch16(void)
{
    uint8_t low = fetch8();
    return (uint16_t)(low | ((uint16_t)fetch8() << 8));
}

static uint16_t read16(uint16_t address)
{
    uint8_t low = cpu_read(address);
    return (uint16_t)(low | ((uint16_t)cpu_read(address + 1) << 8));
}

static uint16_t zp16(uint8_t address)
{
    uint8_t low = cpu_read(address);
    return (uint16_t)(low | ((uint16_t)cpu_read((uint8_t)(address + 1)) << 8));
}

static uint16_t indirect_bug(uint16_t address)
{
    uint8_t low = cpu_read(address);
    uint16_t high_address = (address & 0xff00) | (uint8_t)(address + 1);
    return (uint16_t)(low | ((uint16_t)cpu_read(high_address) << 8));
}

static uint16_t address_mode(int mode)
{
    switch (mode)
    {
        case 0: return fetch8();
        case 1: return (uint8_t)(fetch8() + n.cpu.x);
        case 2: return (uint8_t)(fetch8() + n.cpu.y);
        case 3: return fetch16();
        case 4: return (uint16_t)(fetch16() + n.cpu.x);
        case 5: return (uint16_t)(fetch16() + n.cpu.y);
        case 6: return zp16((uint8_t)(fetch8() + n.cpu.x));
        default: return (uint16_t)(zp16(fetch8()) + n.cpu.y);
    }
}

static void compare(uint8_t reg, uint8_t value)
{
    uint8_t result = (uint8_t)(reg - value);
    n.cpu.p = (n.cpu.p & ~F_C) | (reg >= value ? F_C : 0);
    set_nz(result);
}

static void adc(uint8_t value)
{
    unsigned int sum = n.cpu.a + value + (n.cpu.p & F_C ? 1 : 0);
    uint8_t result = (uint8_t)sum;
    n.cpu.p = (n.cpu.p & ~(F_C | F_V)) |
              (sum > 255 ? F_C : 0) |
              ((~(n.cpu.a ^ value) & (n.cpu.a ^ result) & 0x80) ? F_V : 0);
    n.cpu.a = result;
    set_nz(n.cpu.a);
}

static void sbc(uint8_t value)
{
    adc((uint8_t)~value);
}

static void branch(int condition)
{
    int8_t offset = (int8_t)fetch8();
    if (condition)
        n.cpu.pc = (uint16_t)(n.cpu.pc + offset);
}

static uint16_t ppu_mirror_address(uint16_t address)
{
    unsigned int table;
    unsigned int offset;
    address = (uint16_t)((address - 0x2000) & 0x0fff);
    table = address >> 10;
    offset = address & 0x3ff;
    if (n.mirroring == 0) table = 0;
    else if (n.mirroring == 1) table = 1;
    else if (n.mirroring == 2) table &= 1;
    else table >>= 1;
    return (uint16_t)(table * 0x400 + offset);
}

static void mmc1_apply_control(void)
{
    switch (n.mmc1_control & 3)
    {
        case 0: n.mirroring = 0; break;
        case 1: n.mirroring = 1; break;
        case 2: n.mirroring = 2; break;
        default: n.mirroring = 3; break;
    }
}

static void mmc1_write(uint16_t address, uint8_t value)
{
    unsigned int complete;
    if (value & 0x80)
    {
        n.mmc1_shift = 0x10;
        n.mmc1_control |= 0x0c;
        mmc1_apply_control();
        return;
    }
    complete = n.mmc1_shift & 1;
    n.mmc1_shift = (n.mmc1_shift >> 1) | ((value & 1) << 4);
    if (!complete) return;
    value = n.mmc1_shift & 0x1f;
    if (address < 0xa000)
    {
        n.mmc1_control = value;
        mmc1_apply_control();
    }
    else if (address < 0xc000) n.mmc1_chr0 = value;
    else if (address < 0xe000) n.mmc1_chr1 = value;
    else n.mmc1_prg = value;
    n.mmc1_shift = 0x10;
    n.background_dirty = 1;
}

static void mmc3_update_banks(void)
{
    unsigned int prg_banks = n.prg_size >> 13;
    unsigned int chr_banks = n.chr_size >> 10;
    unsigned int slot;
    unsigned int r6 = n.mmc3_bank[6] % prg_banks;
    unsigned int r7 = n.mmc3_bank[7] % prg_banks;
    n.mmc3_prg_base[1] = r7 * 0x2000u;
    n.mmc3_prg_base[3] = (prg_banks - 1) * 0x2000u;
    if (n.mmc3_select & 0x40)
    {
        n.mmc3_prg_base[0] = (prg_banks - 2) * 0x2000u;
        n.mmc3_prg_base[2] = r6 * 0x2000u;
    }
    else
    {
        n.mmc3_prg_base[0] = r6 * 0x2000u;
        n.mmc3_prg_base[2] = (prg_banks - 2) * 0x2000u;
    }
    for (slot = 0; slot < 8; slot++)
    {
        unsigned int mapped = (n.mmc3_select & 0x80) ? (slot ^ 4) : slot;
        unsigned int bank;
        if (mapped < 4)
            bank = (n.mmc3_bank[mapped >> 1] & 0xfe) + (mapped & 1);
        else
            bank = n.mmc3_bank[mapped - 2];
        n.mmc3_chr_base[slot] = (bank % chr_banks) * 0x400u;
    }
}

static unsigned int mmc3_chr_offset(uint16_t address)
{
    return n.mmc3_chr_base[address >> 10] + (address & 0x3ff);
}

static uint8_t ppu_pattern_read(uint16_t address, unsigned int scanline)
{
    if (n.mapper == 4 && scanline < 240)
        return n.chr[n.line_chr_base[scanline][address >> 10] +
                     (address & 0x3ff)];
    return n.chr[address & 0x1fff];
}

static void ppu_snapshot_scanline(unsigned int scanline)
{
    if (scanline >= 240) return;
    n.line_ppu_ctrl[scanline] = n.ppu_ctrl;
    n.line_scroll_x[scanline] = n.scroll_x;
    n.line_scroll_y[scanline] = n.scroll_y;
    if (n.mapper == 4)
        memcpy(n.line_chr_base[scanline], n.mmc3_chr_base,
               sizeof(n.mmc3_chr_base));
}

static void mmc3_write(uint16_t address, uint8_t value)
{
    switch (address & 0xe001)
    {
        case 0x8000:
            n.mmc3_select = value;
            mmc3_update_banks();
            break;
        case 0x8001:
            n.mmc3_bank[n.mmc3_select & 7] = value;
            mmc3_update_banks();
            n.background_dirty = 1;
            break;
        case 0xa000:
            n.mirroring = (value & 1) ? 3 : 2;
            n.background_dirty = 1;
            break;
        case 0xa001: n.mmc3_prg_ram_enabled = (value & 0x80) != 0; break;
        case 0xc000: n.mmc3_irq_latch = value; break;
        case 0xc001: n.mmc3_irq_reload = 1; break;
        case 0xe000:
            n.mmc3_irq_enabled = 0;
            n.mmc3_irq_pending = 0;
            break;
        case 0xe001: n.mmc3_irq_enabled = 1; break;
    }
}

static void mmc3_clock_scanline(unsigned int scanline)
{
    if (n.mmc3_irq_counter == 0 || n.mmc3_irq_reload)
    {
        n.mmc3_irq_counter = n.mmc3_irq_latch;
        n.mmc3_irq_reload = 0;
    }
    else
        n.mmc3_irq_counter--;
    if (!n.mmc3_irq_counter && n.mmc3_irq_enabled)
    {
        n.mmc3_irq_pending = 1;
        if (n.mmc3_split_scanline == 0xff && scanline < 240)
            n.mmc3_split_scanline = (uint8_t)scanline;
    }
}

static uint8_t prg_read(uint16_t address)
{
    unsigned int offset;
    if (n.mapper == 0)
        return n.prg[(address - 0x8000) & (n.prg_size - 1)];
    if (n.mapper == 4)
    {
        unsigned int slot = (address - 0x8000) >> 13;
        return n.prg[n.mmc3_prg_base[slot] + (address & 0x1fff)];
    }
    {
        unsigned int banks = n.prg_size >> 14;
        unsigned int mode = (n.mmc1_control >> 2) & 3;
        unsigned int bank = n.mmc1_prg & 0x0f;
        if (mode < 2)
            offset = ((bank & ~1u) * 0x4000u) + (address - 0x8000);
        else if (mode == 2)
            offset = address < 0xc000 ? (unsigned int)(address - 0x8000) :
                     bank * 0x4000u + address - 0xc000;
        else
            offset = address < 0xc000 ? bank * 0x4000u + address - 0x8000 :
                     (banks - 1) * 0x4000u + address - 0xc000;
        if (offset >= n.prg_size) offset %= n.prg_size;
        return n.prg[offset];
    }
}

static void dmc_restart_sample(void)
{
    n.dmc_address = n.dmc_sample_address;
    n.dmc_bytes_remaining = n.dmc_sample_length;
}

static uint8_t ppu_read(uint16_t address)
{
    address &= 0x3fff;
    if (address < 0x2000)
        return n.chr[n.mapper == 4 ? mmc3_chr_offset(address) : address];
    if (address < 0x3f00)
        return n.nametable[ppu_mirror_address(address)];
    address &= 0x1f;
    if ((address & 0x13) == 0x10)
        address &= 0x0f;
    return n.palette[address];
}

static void ppu_write(uint16_t address, uint8_t value)
{
    address &= 0x3fff;
    if (address < 0x2000)
    {
        if (n.chr_ram)
        {
            n.chr[n.mapper == 4 ? mmc3_chr_offset(address) : address] = value;
            n.background_dirty = 1;
        }
    }
    else if (address < 0x3f00)
    {
        n.nametable[ppu_mirror_address(address)] = value;
        n.background_dirty = 1;
    }
    else
    {
        address &= 0x1f;
        if ((address & 0x13) == 0x10)
            address &= 0x0f;
        n.palette[address] = value & 0x3f;
        n.background_dirty = 1;
    }
}

static uint8_t ppu_register_read(uint16_t address)
{
    uint8_t value = 0;
    switch (address & 7)
    {
        case 2:
            value = n.ppu_status;
            n.ppu_status &= ~0x80;
            n.write_toggle = 0;
            break;
        case 4:
            value = n.oam[n.oam_addr];
            break;
        case 7:
            value = ppu_read(n.vram_addr);
            if ((n.vram_addr & 0x3fff) < 0x3f00)
            {
                uint8_t buffered = n.read_buffer;
                n.read_buffer = value;
                value = buffered;
            }
            n.vram_addr += (n.ppu_ctrl & 4) ? 32 : 1;
            break;
        default:
            break;
    }
    return value;
}

static void ppu_register_write(uint16_t address, uint8_t value)
{
    switch (address & 7)
    {
        case 0:
            n.ppu_ctrl = value;
            n.temp_addr = (n.temp_addr & 0xf3ff) | ((value & 3) << 10);
            n.background_dirty = 1;
            break;
        case 1: n.ppu_mask = value; n.background_dirty = 1; break;
        case 3: n.oam_addr = value; break;
        case 4: n.oam[n.oam_addr++] = value; break;
        case 5:
            if (!n.write_toggle)
            {
                n.scroll_x = value;
                n.fine_x = value & 7;
                n.temp_addr = (n.temp_addr & 0xffe0) | (value >> 3);
            }
            else
            {
                n.scroll_y = value;
                n.temp_addr = (n.temp_addr & 0x8c1f) |
                              ((value & 7) << 12) | ((value & 0xf8) << 2);
            }
            n.write_toggle ^= 1;
            break;
        case 6:
            if (!n.write_toggle)
                n.temp_addr = (n.temp_addr & 0x00ff) | ((value & 0x3f) << 8);
            else
            {
                n.temp_addr = (n.temp_addr & 0xff00) | value;
                n.vram_addr = n.temp_addr;
            }
            n.write_toggle ^= 1;
            break;
        case 7:
            ppu_write(n.vram_addr, value);
            n.vram_addr += (n.ppu_ctrl & 4) ? 32 : 1;
            break;
        default:
            break;
    }
}

static uint8_t cpu_read(uint16_t address)
{
    if (address < 0x2000)
        return n.ram[address & 0x7ff];
    if (address < 0x4000)
        return ppu_register_read(address);
    if (address == 0x4015)
        return (n.pulse[0].length ? 1 : 0) |
               (n.pulse[1].length ? 2 : 0) |
               (n.triangle_length ? 4 : 0) |
               (n.noise_length ? 8 : 0) |
               (n.dmc_bytes_remaining ? 0x10 : 0);
    if (address == 0x4016)
    {
        uint8_t value = n.controller_shift & 1;
        n.controller_reads++;
        if (!n.controller_strobe)
            n.controller_shift = (n.controller_shift >> 1) | 0x80;
        return value | 0x40;
    }
    if (address >= 0x6000 && address < 0x8000)
    {
        if (n.mapper == 4 && !n.mmc3_prg_ram_enabled) return 0;
        return n.prg_ram[address - 0x6000];
    }
    if (address >= 0x8000) return prg_read(address);
    return 0;
}

static void apu_write(uint16_t address, uint8_t value)
{
    static const uint8_t length_table[32] =
    {
        10,254,20,2,40,4,80,6,160,8,60,10,14,12,26,14,
        12,16,24,18,48,20,96,22,192,24,72,26,16,28,32,30
    };
    int channel;
    if (address >= 0x4000 && address <= 0x4007)
    {
        channel = (address - 0x4000) >> 2;
        switch (address & 3)
        {
            case 0: n.pulse[channel].control = value; break;
            case 1:
                n.pulse[channel].sweep = value;
                n.pulse[channel].sweep_reload = 1;
                break;
            case 2: n.pulse[channel].timer =
                        (n.pulse[channel].timer & 0x700) | value; break;
            case 3:
                n.pulse[channel].timer =
                    (n.pulse[channel].timer & 0xff) | ((value & 7) << 8);
                if (n.apu_enable & (1u << channel))
                    n.pulse[channel].length = length_table[value >> 3];
                n.pulse[channel].envelope_start = 1;
                n.pulse[channel].phase = 0;
                break;
            default: break; /* sweep is intentionally approximate */
        }
    }
    else if (address == 0x4008) n.triangle_control = value;
    else if (address == 0x400a)
        n.triangle_timer = (n.triangle_timer & 0x700) | value;
    else if (address == 0x400b)
    {
        n.triangle_timer = (n.triangle_timer & 0xff) | ((value & 7) << 8);
        if (n.apu_enable & 4) n.triangle_length = length_table[value >> 3];
        n.triangle_reload = 1;
    }
    else if (address == 0x400c) n.noise_control = value;
    else if (address == 0x400e)
    {
        static const uint16_t periods[16] =
            { 4,8,16,32,64,96,128,160,202,254,380,508,762,1016,2034,4068 };
        n.noise_period = periods[value & 15];
        n.noise_mode = value & 0x80;
    }
    else if (address == 0x400f)
    {
        if (n.apu_enable & 8) n.noise_length = length_table[value >> 3];
        n.noise_envelope_start = 1;
    }
    else if (address == 0x4010)
        n.dmc_control = value;
    else if (address == 0x4011) n.dmc_output = value & 0x7f;
    else if (address == 0x4012)
        n.dmc_sample_address = (uint16_t)(0xc000 | ((uint16_t)value << 6));
    else if (address == 0x4013)
        n.dmc_sample_length = (uint16_t)(((uint16_t)value << 4) + 1);
    else if (address == 0x4017)
    {
        n.apu_frame_control = value;
        n.apu_cpu_cycles = 0;
        n.apu_sequence_step = 0;
        if (value & 0x80)
        {
            apu_clock_quarter();
            apu_clock_half();
        }
    }
    else if (address == 0x4015)
    {
        n.apu_enable = value;
        if (!(value & 1)) n.pulse[0].length = 0;
        if (!(value & 2)) n.pulse[1].length = 0;
        if (!(value & 4)) n.triangle_length = 0;
        if (!(value & 8)) n.noise_length = 0;
        if (!(value & 0x10)) n.dmc_bytes_remaining = 0;
        else if (!n.dmc_bytes_remaining) dmc_restart_sample();
    }
}

static void apu_clock_quarter(void)
{
    unsigned int channel;
    for (channel = 0; channel < 2; channel++)
    {
        struct nes550d_apu_pulse *pulse = &n.pulse[channel];
        if (pulse->envelope_start)
        {
            pulse->envelope_start = 0;
            pulse->envelope = 15;
            pulse->envelope_divider = pulse->control & 15;
        }
        else if (!pulse->envelope_divider)
        {
            pulse->envelope_divider = pulse->control & 15;
            if (pulse->envelope) pulse->envelope--;
            else if (pulse->control & 0x20) pulse->envelope = 15;
        }
        else pulse->envelope_divider--;
    }
    if (n.noise_envelope_start)
    {
        n.noise_envelope_start = 0;
        n.noise_envelope = 15;
        n.noise_envelope_divider = n.noise_control & 15;
    }
    else if (!n.noise_envelope_divider)
    {
        n.noise_envelope_divider = n.noise_control & 15;
        if (n.noise_envelope) n.noise_envelope--;
        else if (n.noise_control & 0x20) n.noise_envelope = 15;
    }
    else n.noise_envelope_divider--;
    if (n.triangle_reload)
        n.triangle_linear = n.triangle_control & 0x7f;
    else if (n.triangle_linear)
        n.triangle_linear--;
    if (!(n.triangle_control & 0x80)) n.triangle_reload = 0;
}

static unsigned int apu_sweep_target(unsigned int channel)
{
    struct nes550d_apu_pulse *pulse = &n.pulse[channel];
    unsigned int change = pulse->timer >> (pulse->sweep & 7);
    if (pulse->sweep & 8)
        return pulse->timer - change - (channel == 0 ? 1 : 0);
    return pulse->timer + change;
}

static void apu_clock_half(void)
{
    unsigned int channel;
    for (channel = 0; channel < 2; channel++)
    {
        struct nes550d_apu_pulse *pulse = &n.pulse[channel];
        unsigned int shift = pulse->sweep & 7;
        unsigned int target = shift ? apu_sweep_target(channel) : 0;
        if (!pulse->sweep_divider && (pulse->sweep & 0x80) && shift &&
            pulse->timer >= 8 && target <= 0x7ff)
            pulse->timer = (uint16_t)target;
        if (!pulse->sweep_divider || pulse->sweep_reload)
            pulse->sweep_divider = (pulse->sweep >> 4) & 7;
        else
            pulse->sweep_divider--;
        pulse->sweep_reload = 0;
        if (pulse->length && !(pulse->control & 0x20)) pulse->length--;
    }
    if (n.triangle_length && !(n.triangle_control & 0x80))
        n.triangle_length--;
    if (n.noise_length && !(n.noise_control & 0x20)) n.noise_length--;
}

static void apu_advance_cycles(unsigned int cycles)
{
    n.apu_cpu_cycles += cycles;
    while (n.apu_cpu_cycles >= 7457)
    {
        uint8_t step = n.apu_sequence_step++;
        n.apu_cpu_cycles -= 7457;
        if (n.apu_frame_control & 0x80)
        {
            if (step != 3) apu_clock_quarter();
            if (step == 1 || step == 4) apu_clock_half();
            if (n.apu_sequence_step >= 5) n.apu_sequence_step = 0;
        }
        else
        {
            apu_clock_quarter();
            if (step == 1 || step == 3) apu_clock_half();
            if (n.apu_sequence_step >= 4) n.apu_sequence_step = 0;
        }
    }
}

static void cpu_write(uint16_t address, uint8_t value)
{
    if (address < 0x2000)
        n.ram[address & 0x7ff] = value;
    else if (address < 0x4000)
        ppu_register_write(address, value);
    else if (address == 0x4014)
    {
        unsigned int i;
        uint16_t source = (uint16_t)value << 8;
        for (i = 0; i < 256; i++)
            n.oam[n.oam_addr++] = cpu_read(source + i);
        cpu_stall_cycles += 513;
    }
    else if (address == 0x4016)
    {
        n.controller_strobe = value & 1;
        if (n.controller_strobe || !(value & 1))
        {
            n.controller_shift = n.buttons;
            n.last_latched_buttons = n.buttons;
            n.observed_buttons |= n.buttons;
            n.controller_latches++;
        }
    }
    else if (address >= 0x4000 && address <= 0x4017)
        apu_write(address, value);
    else if (address >= 0x6000 && address < 0x8000 &&
             (n.mapper != 4 || n.mmc3_prg_ram_enabled))
        n.prg_ram[address - 0x6000] = value;
    else if (address >= 0x8000 && n.mapper == 1)
        mmc1_write(address, value);
    else if (address >= 0x8000 && n.mapper == 4)
        mmc3_write(address, value);
}

static int cpu_step(void)
{
    if (n.cpu.pc == 0xc4aa || n.cpu.pc == 0xc5c3)
        n.debug_start_checks++;
    uint8_t op = fetch8();
    uint16_t a;
    uint8_t v;
    unsigned int shift;
    switch (op)
    {
        case 0x00: n.cpu.pc++; push(n.cpu.pc >> 8); push(n.cpu.pc); push(n.cpu.p | F_B); n.cpu.p |= F_I; n.cpu.pc = read16(0xfffe); return 7;
        case 0x08: push(n.cpu.p | F_B | F_U); return 3;
        case 0x18: n.cpu.p &= ~F_C; return 2;
        case 0x28: n.cpu.p = (pull() | F_U) & ~F_B; return 4;
        case 0x38: n.cpu.p |= F_C; return 2;
        case 0x40: n.cpu.p = (pull() | F_U) & ~F_B; n.cpu.pc = pull(); n.cpu.pc |= (uint16_t)pull() << 8; return 6;
        case 0x48: push(n.cpu.a); return 3;
        case 0x58: n.cpu.p &= ~F_I; return 2;
        case 0x60: n.cpu.pc = pull(); n.cpu.pc |= (uint16_t)pull() << 8; n.cpu.pc++; return 6;
        case 0x68: n.cpu.a = pull(); set_nz(n.cpu.a); return 4;
        case 0x78: n.cpu.p |= F_I; return 2;
        case 0x88: n.cpu.y--; set_nz(n.cpu.y); return 2;
        case 0x98: n.cpu.a = n.cpu.y; set_nz(n.cpu.a); return 2;
        case 0xa8: n.cpu.y = n.cpu.a; set_nz(n.cpu.y); return 2;
        case 0xb8: n.cpu.p &= ~F_V; return 2;
        case 0xc8: n.cpu.y++; set_nz(n.cpu.y); return 2;
        case 0xd8: n.cpu.p &= ~F_D; return 2;
        case 0xe8: n.cpu.x++; set_nz(n.cpu.x); return 2;
        case 0xf8: n.cpu.p |= F_D; return 2;
        case 0x8a: n.cpu.a = n.cpu.x; set_nz(n.cpu.a); return 2;
        case 0x9a: n.cpu.s = n.cpu.x; return 2;
        case 0xaa: n.cpu.x = n.cpu.a; set_nz(n.cpu.x); return 2;
        case 0xba: n.cpu.x = n.cpu.s; set_nz(n.cpu.x); return 2;
        case 0xca: n.cpu.x--; set_nz(n.cpu.x); return 2;
        case 0xea: return 2;

        case 0x10: branch(!(n.cpu.p & F_N)); return 2;
        case 0x30: branch(n.cpu.p & F_N); return 2;
        case 0x50: branch(!(n.cpu.p & F_V)); return 2;
        case 0x70: branch(n.cpu.p & F_V); return 2;
        case 0x90: branch(!(n.cpu.p & F_C)); return 2;
        case 0xb0: branch(n.cpu.p & F_C); return 2;
        case 0xd0: branch(!(n.cpu.p & F_Z)); return 2;
        case 0xf0:
        {
            int8_t offset = (int8_t)fetch8();
            if (n.cpu.p & F_Z)
            {
                n.cpu.pc = (uint16_t)(n.cpu.pc + offset);
                /* Common NROM frame wait: CMP zp; BEQ back to CMP. The
                 * compared memory is changed by NMI, so executing it thousands
                 * of times before vblank has no externally visible effect. */
                if (offset == -4 && n.mapper != 4) cpu_idle_until_vblank = 1;
            }
            return 2;
        }

        case 0x20: a = fetch16(); n.cpu.pc--; push(n.cpu.pc >> 8); push(n.cpu.pc); n.cpu.pc = a; return 6;
        case 0x4c: n.cpu.pc = fetch16(); return 3;
        case 0x6c: n.cpu.pc = indirect_bug(fetch16()); return 5;

#define LOAD_CASES(BASE, REG) \
        case BASE+0x00: REG=cpu_read(address_mode(6)); set_nz(REG); return 6; \
        case BASE+0x04: REG=cpu_read(address_mode(0)); set_nz(REG); return 3; \
        case BASE+0x08: REG=fetch8(); set_nz(REG); return 2; \
        case BASE+0x0c: REG=cpu_read(address_mode(3)); set_nz(REG); return 4; \
        case BASE+0x10: REG=cpu_read(address_mode(7)); set_nz(REG); return 5; \
        case BASE+0x14: REG=cpu_read(address_mode(1)); set_nz(REG); return 4; \
        case BASE+0x18: REG=cpu_read(address_mode(5)); set_nz(REG); return 4; \
        case BASE+0x1c: REG=cpu_read(address_mode(4)); set_nz(REG); return 4
        LOAD_CASES(0xa1, n.cpu.a);
        case 0xa2: n.cpu.x=fetch8(); set_nz(n.cpu.x); return 2;
        case 0xa6: n.cpu.x=cpu_read(address_mode(0)); set_nz(n.cpu.x); return 3;
        case 0xae: n.cpu.x=cpu_read(address_mode(3)); set_nz(n.cpu.x); return 4;
        case 0xb6: n.cpu.x=cpu_read(address_mode(2)); set_nz(n.cpu.x); return 4;
        case 0xbe: n.cpu.x=cpu_read(address_mode(5)); set_nz(n.cpu.x); return 4;
        case 0xa0: n.cpu.y=fetch8(); set_nz(n.cpu.y); return 2;
        case 0xa4: n.cpu.y=cpu_read(address_mode(0)); set_nz(n.cpu.y); return 3;
        case 0xac: n.cpu.y=cpu_read(address_mode(3)); set_nz(n.cpu.y); return 4;
        case 0xb4: n.cpu.y=cpu_read(address_mode(1)); set_nz(n.cpu.y); return 4;
        case 0xbc: n.cpu.y=cpu_read(address_mode(4)); set_nz(n.cpu.y); return 4;

        case 0x81: cpu_write(address_mode(6),n.cpu.a); return 6;
        case 0x85: cpu_write(address_mode(0),n.cpu.a); return 3;
        case 0x8d: cpu_write(address_mode(3),n.cpu.a); return 4;
        case 0x91: cpu_write(address_mode(7),n.cpu.a); return 6;
        case 0x95: cpu_write(address_mode(1),n.cpu.a); return 4;
        case 0x99: cpu_write(address_mode(5),n.cpu.a); return 5;
        case 0x9d: cpu_write(address_mode(4),n.cpu.a); return 5;
        case 0x84: cpu_write(address_mode(0),n.cpu.y); return 3;
        case 0x8c: cpu_write(address_mode(3),n.cpu.y); return 4;
        case 0x94: cpu_write(address_mode(1),n.cpu.y); return 4;
        case 0x86: cpu_write(address_mode(0),n.cpu.x); return 3;
        case 0x8e: cpu_write(address_mode(3),n.cpu.x); return 4;
        case 0x96: cpu_write(address_mode(2),n.cpu.x); return 4;

#define ALU_CASES(B, FN) \
        case B+0x00: FN(cpu_read(address_mode(6))); return 6; \
        case B+0x04: FN(cpu_read(address_mode(0))); return 3; \
        case B+0x08: FN(fetch8()); return 2; \
        case B+0x0c: FN(cpu_read(address_mode(3))); return 4; \
        case B+0x10: FN(cpu_read(address_mode(7))); return 5; \
        case B+0x14: FN(cpu_read(address_mode(1))); return 4; \
        case B+0x18: FN(cpu_read(address_mode(5))); return 4; \
        case B+0x1c: FN(cpu_read(address_mode(4))); return 4
        ALU_CASES(0x61, adc);
        ALU_CASES(0xe1, sbc);

#define LOGIC_CASES(B, OP) \
        case B+0x00: n.cpu.a OP cpu_read(address_mode(6)); set_nz(n.cpu.a); return 6; \
        case B+0x04: n.cpu.a OP cpu_read(address_mode(0)); set_nz(n.cpu.a); return 3; \
        case B+0x08: n.cpu.a OP fetch8(); set_nz(n.cpu.a); return 2; \
        case B+0x0c: n.cpu.a OP cpu_read(address_mode(3)); set_nz(n.cpu.a); return 4; \
        case B+0x10: n.cpu.a OP cpu_read(address_mode(7)); set_nz(n.cpu.a); return 5; \
        case B+0x14: n.cpu.a OP cpu_read(address_mode(1)); set_nz(n.cpu.a); return 4; \
        case B+0x18: n.cpu.a OP cpu_read(address_mode(5)); set_nz(n.cpu.a); return 4; \
        case B+0x1c: n.cpu.a OP cpu_read(address_mode(4)); set_nz(n.cpu.a); return 4
        LOGIC_CASES(0x01, |=);
        LOGIC_CASES(0x21, &=);
        LOGIC_CASES(0x41, ^=);

        case 0x24: v=cpu_read(address_mode(0)); n.cpu.p=(n.cpu.p&~(F_N|F_V|F_Z))|(v&(F_N|F_V))|((n.cpu.a&v)?0:F_Z); return 3;
        case 0x2c: v=cpu_read(address_mode(3)); n.cpu.p=(n.cpu.p&~(F_N|F_V|F_Z))|(v&(F_N|F_V))|((n.cpu.a&v)?0:F_Z); return 4;

#define CMP_CASES(B, REG) \
        case B+0x00: compare(REG,cpu_read(address_mode(6))); return 6; \
        case B+0x04: compare(REG,cpu_read(address_mode(0))); return 3; \
        case B+0x08: compare(REG,fetch8()); return 2; \
        case B+0x0c: compare(REG,cpu_read(address_mode(3))); return 4; \
        case B+0x10: compare(REG,cpu_read(address_mode(7))); return 5; \
        case B+0x14: compare(REG,cpu_read(address_mode(1))); return 4; \
        case B+0x18: compare(REG,cpu_read(address_mode(5))); return 4; \
        case B+0x1c: compare(REG,cpu_read(address_mode(4))); return 4
        CMP_CASES(0xc1,n.cpu.a);
        case 0xe0: compare(n.cpu.x,fetch8()); return 2;
        case 0xe4: compare(n.cpu.x,cpu_read(address_mode(0))); return 3;
        case 0xec: compare(n.cpu.x,cpu_read(address_mode(3))); return 4;
        case 0xc0: compare(n.cpu.y,fetch8()); return 2;
        case 0xc4: compare(n.cpu.y,cpu_read(address_mode(0))); return 3;
        case 0xcc: compare(n.cpu.y,cpu_read(address_mode(3))); return 4;

        case 0xe6: a=address_mode(0); v=cpu_read(a)+1; cpu_write(a,v); set_nz(v); return 5;
        case 0xee: a=address_mode(3); v=cpu_read(a)+1; cpu_write(a,v); set_nz(v); return 6;
        case 0xf6: a=address_mode(1); v=cpu_read(a)+1; cpu_write(a,v); set_nz(v); return 6;
        case 0xfe: a=address_mode(4); v=cpu_read(a)+1; cpu_write(a,v); set_nz(v); return 7;
        case 0xc6: a=address_mode(0); v=cpu_read(a)-1; cpu_write(a,v); set_nz(v); return 5;
        case 0xce: a=address_mode(3); v=cpu_read(a)-1; cpu_write(a,v); set_nz(v); return 6;
        case 0xd6: a=address_mode(1); v=cpu_read(a)-1; cpu_write(a,v); set_nz(v); return 6;
        case 0xde: a=address_mode(4); v=cpu_read(a)-1; cpu_write(a,v); set_nz(v); return 7;

        case 0x0a: shift=n.cpu.a>>7; n.cpu.a<<=1; n.cpu.p=(n.cpu.p&~F_C)|(shift?F_C:0); set_nz(n.cpu.a); return 2;
        case 0x4a: shift=n.cpu.a&1; n.cpu.a>>=1; n.cpu.p=(n.cpu.p&~F_C)|(shift?F_C:0); set_nz(n.cpu.a); return 2;
        case 0x2a: shift=n.cpu.a>>7; n.cpu.a=(n.cpu.a<<1)|(n.cpu.p&F_C?1:0); n.cpu.p=(n.cpu.p&~F_C)|(shift?F_C:0); set_nz(n.cpu.a); return 2;
        case 0x6a: shift=n.cpu.a&1; n.cpu.a=(n.cpu.a>>1)|(n.cpu.p&F_C?0x80:0); n.cpu.p=(n.cpu.p&~F_C)|(shift?F_C:0); set_nz(n.cpu.a); return 2;

#define MEM_SHIFT(OP, MODE, KIND, CYC) case OP: a=address_mode(MODE); v=cpu_read(a); shift=((KIND==0||KIND==2)?v>>7:v&1); if(KIND==0)v<<=1; else if(KIND==1)v>>=1; else if(KIND==2){v=(v<<1)|(n.cpu.p&F_C?1:0);} else {v=(v>>1)|(n.cpu.p&F_C?0x80:0);} cpu_write(a,v); n.cpu.p=(n.cpu.p&~F_C)|(shift?F_C:0); set_nz(v); return CYC
        MEM_SHIFT(0x06,0,0,5); MEM_SHIFT(0x0e,3,0,6); MEM_SHIFT(0x16,1,0,6); MEM_SHIFT(0x1e,4,0,7);
        MEM_SHIFT(0x46,0,1,5); MEM_SHIFT(0x4e,3,1,6); MEM_SHIFT(0x56,1,1,6); MEM_SHIFT(0x5e,4,1,7);
        MEM_SHIFT(0x26,0,2,5); MEM_SHIFT(0x2e,3,2,6); MEM_SHIFT(0x36,1,2,6); MEM_SHIFT(0x3e,4,2,7);
        MEM_SHIFT(0x66,0,3,5); MEM_SHIFT(0x6e,3,3,6); MEM_SHIFT(0x76,1,3,6); MEM_SHIFT(0x7e,4,3,7);

        /* Common two-byte unofficial NOPs; harmless for tolerant NROM use. */
        case 0x04: case 0x44: case 0x64: case 0x80: case 0x82:
        case 0x89: case 0xc2: case 0xe2: fetch8(); return 2;
        case 0x0c: fetch16(); return 4;
        default:
            core_error_text = "Unsupported 6502 opcode";
            n.active = 0;
            return 2;
    }
}

static void cpu_nmi(void)
{
    push(n.cpu.pc >> 8);
    push(n.cpu.pc);
    push((n.cpu.p & ~F_B) | F_U);
    n.cpu.p |= F_I;
    n.cpu.pc = read16(0xfffa);
}

static int cpu_run_step(void)
{
    int cycles;
    if (n.mmc3_irq_pending && !(n.cpu.p & F_I))
    {
        push(n.cpu.pc >> 8);
        push(n.cpu.pc);
        push((n.cpu.p & ~F_B) | F_U);
        n.cpu.p |= F_I;
        n.cpu.pc = read16(0xfffe);
        cycles = 7;
    }
    else
        cycles = cpu_step();
    if (cpu_stall_cycles)
    {
        cycles += cpu_stall_cycles;
        cpu_stall_cycles = 0;
    }
    apu_advance_cycles((unsigned int)cycles);
    return cycles;
}

static void render_background(uint8_t *opaque)
{
    int y, x;
    uint16_t pattern = (n.ppu_ctrl & 0x10) ? 0x1000 : 0;
    uint8_t universal = n.palette[0] & 0x3f;
    memset(opaque, 0, 256 * 240);
    memset(n.framebuffer, universal, sizeof(n.framebuffer));
    if (n.mapper != 4 && !n.scroll_x && !n.scroll_y)
    {
        int tile_y, tile_x, row, column;
        unsigned int table_base = ppu_mirror_address(
            (uint16_t)(0x2000 | ((n.ppu_ctrl & 3) << 10)));
        for (tile_y = 0; tile_y < 30; tile_y++)
            for (tile_x = 0; tile_x < 32; tile_x++)
            {
                uint8_t tile = n.nametable[table_base + tile_y * 32 + tile_x];
                uint8_t attribute = n.nametable[table_base + 0x3c0 +
                    (tile_y >> 2) * 8 + (tile_x >> 2)];
                int quadrant = ((tile_y & 2) ? 4 : 0) |
                               ((tile_x & 2) ? 2 : 0);
                uint8_t palette_index = (attribute >> quadrant) & 3;
                uint8_t colors[4];
                colors[0] = universal;
                colors[1] = n.palette[palette_index * 4 + 1] & 0x3f;
                colors[2] = n.palette[palette_index * 4 + 2] & 0x3f;
                colors[3] = n.palette[palette_index * 4 + 3] & 0x3f;
                for (row = 0; row < 8; row++)
                {
                    uint8_t low = ppu_pattern_read(
                        pattern + tile * 16 + row, tile_y * 8 + row);
                    uint8_t high = ppu_pattern_read(
                        pattern + tile * 16 + row + 8, tile_y * 8 + row);
                    unsigned int output =
                        (tile_y * 8 + row) * 256 + tile_x * 8;
                    for (column = 0; column < 8; column++)
                    {
                        int bit = 7 - column;
                        uint8_t pixel = ((low >> bit) & 1) |
                                        (((high >> bit) & 1) << 1);
                        opaque[output + column] = pixel != 0;
                        n.framebuffer[output + column] = colors[pixel];
                    }
                }
            }
        return;
    }
    for (y = 0; y < 240; y++)
    {
        uint8_t control = n.mapper == 4 ? n.line_ppu_ctrl[y] : n.ppu_ctrl;
        uint8_t scroll_x = n.mapper == 4 ? n.line_scroll_x[y] : n.scroll_x;
        uint8_t scroll_y = n.mapper == 4 ? n.line_scroll_y[y] : n.scroll_y;
        unsigned int origin_x;
        unsigned int origin_y;
        pattern = (control & 0x10) ? 0x1000 : 0;
        origin_x = (control & 1) ? 256 : 0;
        origin_y = (control & 2) ? 240 : 0;
        unsigned int world_y = (origin_y + scroll_y + y) % 480;
        unsigned int table_y = world_y >= 240 ? 2 : 0;
        int tile_y = (world_y % 240) >> 3;
        int row = world_y & 7;
        for (x = 0; x < 256; x++)
        {
            unsigned int world_x = (origin_x + scroll_x + x) & 0x1ff;
            unsigned int nametable = table_y | (world_x >= 256 ? 1 : 0);
            unsigned int table_base = ppu_mirror_address(
                (uint16_t)(0x2000 + nametable * 0x400));
            int tile_x = (world_x & 0xff) >> 3;
            int column = world_x & 7;
            uint8_t tile = n.nametable[table_base + tile_y * 32 + tile_x];
            uint8_t attribute = n.nametable[table_base + 0x3c0 +
                (tile_y >> 2) * 8 + (tile_x >> 2)];
            int quadrant = ((tile_y & 2) ? 4 : 0) | ((tile_x & 2) ? 2 : 0);
            uint8_t palette_index = (attribute >> quadrant) & 3;
            uint8_t low = ppu_pattern_read(pattern + tile * 16 + row, y);
            uint8_t high = ppu_pattern_read(pattern + tile * 16 + row + 8, y);
            int bit = 7 - column;
            uint8_t pixel = ((low >> bit) & 1) |
                            (((high >> bit) & 1) << 1);
            if (pixel)
            {
                opaque[y * 256 + x] = 1;
                n.framebuffer[y * 256 + x] =
                    n.palette[palette_index * 4 + pixel] & 0x3f;
            }
        }
    }
}

static void render_sprites(const uint8_t *opaque)
{
    int sprite;
    int x_adjust = n.mapper == 1 ? -8 : 0;
    uint16_t pattern_base = (n.ppu_ctrl & 8) ? 0x1000 : 0;
    int sprite_height = (n.ppu_ctrl & 0x20) ? 16 : 8;
    for (sprite = 63; sprite >= 0; sprite--)
    {
        uint8_t sy = n.oam[sprite * 4];
        uint8_t tile = n.oam[sprite * 4 + 1];
        uint8_t attributes = n.oam[sprite * 4 + 2];
        uint8_t sx = n.oam[sprite * 4 + 3];
        int row, column;
        for (row = 0; row < sprite_height; row++)
        {
            int py = sy + 1 + row;
            int source_row = attributes & 0x80 ? sprite_height - 1 - row : row;
            uint16_t sprite_pattern = pattern_base;
            uint8_t sprite_tile = tile;
            uint8_t low, high;
            if (py < 0 || py >= 240) continue;
            if (sprite_height == 16)
            {
                sprite_pattern = (tile & 1) ? 0x1000 : 0;
                sprite_tile = (tile & 0xfe) + (source_row >> 3);
                source_row &= 7;
            }
            low = ppu_pattern_read(
                sprite_pattern + sprite_tile * 16 + source_row,
                (unsigned int)py);
            high = ppu_pattern_read(
                sprite_pattern + sprite_tile * 16 + source_row + 8,
                (unsigned int)py);
            for (column = 0; column < 8; column++)
            {
                int px = (int)sx + column + x_adjust;
                int bit = attributes & 0x40 ? column : 7 - column;
                uint8_t pixel = ((low >> bit) & 1) | (((high >> bit) & 1) << 1);
                if (!pixel || px < 0 || px >= 256) continue;
                if ((attributes & 0x20) && opaque[py * 256 + px]) continue;
                n.framebuffer[py * 256 + px] =
                    n.palette[0x10 + (attributes & 3) * 4 + pixel] & 0x3f;
            }
        }
    }
}

int nes550d_core_init(const uint8_t *rom_data, unsigned int rom_size,
                      const struct nes550d_core_options *options)
{
    unsigned int prg_size, chr_size, offset, mapper;
    (void)options;
    memset(&n, 0, sizeof(n));
    core_error_text = 0;
    if (!rom_data || rom_size < 16 || memcmp(rom_data, "NES\x1a", 4))
    {
        core_error_text = "Invalid iNES image";
        return -1;
    }
    mapper = (rom_data[6] >> 4) | (rom_data[7] & 0xf0);
    if (mapper != 0 && mapper != 1 && mapper != 4)
    {
        core_error_text = "Only Mapper 0, Mapper 1 and Mapper 4 are supported";
        return -1;
    }
    prg_size = rom_data[4] * 16384u;
    chr_size = rom_data[5] * 8192u;
    offset = 16 + ((rom_data[6] & 4) ? 512 : 0);
    if (!prg_size || prg_size > sizeof(n.prg) || chr_size > sizeof(n.chr) ||
        (mapper == 0 && prg_size != 16384 && prg_size != 32768) ||
        offset + prg_size + chr_size > rom_size)
    {
        core_error_text = "Unsupported or truncated cartridge image";
        return -1;
    }
    memcpy(n.prg, rom_data + offset, prg_size);
    n.prg_size = prg_size;
    n.chr_size = chr_size ? chr_size : 8192;
    if (chr_size) memcpy(n.chr, rom_data + offset + prg_size, chr_size);
    else n.chr_ram = 1;
    n.mapper = (uint8_t)mapper;
    n.mirroring = (rom_data[6] & 1) ? 2 : 3;
    n.mmc1_shift = 0x10;
    n.mmc1_control = 0x0c | ((rom_data[6] & 1) ? 2 : 3);
    if (mapper == 1) mmc1_apply_control();
    if (mapper == 4)
    {
        n.mmc3_prg_ram_enabled = 1;
        n.mmc3_bank[6] = 0;
        n.mmc3_bank[7] = 1;
        mmc3_update_banks();
    }
    n.cpu.s = 0xfd;
    n.cpu.p = F_I | F_U;
    n.noise_lfsr = 1;
    n.cpu.pc = read16(0xfffc);
    n.active = 1;
    n.background_dirty = 1;
    return 0;
}

void nes550d_core_set_button(enum nes550d_button button, int pressed)
{
    static const uint8_t masks[NES550D_BUTTON_COUNT] =
        { 0x10, 0x20, 0x40, 0x80, 0x01, 0x02, 0x04, 0x08 };
    if (button >= NES550D_BUTTON_COUNT) return;
    if (pressed) n.buttons |= masks[button];
    else n.buttons &= ~masks[button];
    if (n.controller_strobe) n.controller_shift = n.buttons;
}

void nes550d_core_run_cpu_frame(void)
{
    int cycles = 0;
    int next_scanline_cycle = 114;
    int visible_scanline = 0;
    int sprite_zero_phase = 0;
    int sprite_zero_cycle = n.oam[0] < 239 ?
                            ((int)n.oam[0] + 1) * 114 : 30000;
    if (!n.active) return;
    n.frame_ppu_ctrl = n.ppu_ctrl;
    n.frame_scroll_x = n.scroll_x;
    n.frame_scroll_y = n.scroll_y;
    n.mmc3_split_scanline = 0xff;
    ppu_snapshot_scanline(0);
    cpu_idle_until_vblank = 0;
    n.ppu_status &= ~(0x80 | 0x40);
    while (cycles < 27394 && n.active)
    {
        cycles += cpu_run_step();
        while (visible_scanline < 240 && cycles >= next_scanline_cycle)
        {
            if (n.mapper == 4 && (n.ppu_mask & 0x18))
                mmc3_clock_scanline((unsigned int)visible_scanline);
            ppu_snapshot_scanline((unsigned int)visible_scanline);
            visible_scanline++;
            next_scanline_cycle += 114;
        }
        /* POC raster phase derived from sprite 0's Y coordinate. Pixel-level
         * background overlap remains future work, but this preserves the
         * scanline relationship used by split-screen games. */
        if (!sprite_zero_phase && cycles >= sprite_zero_cycle)
        {
            sprite_zero_phase = 1;
            if ((n.ppu_mask & 0x18) == 0x18)
                n.ppu_status |= 0x40;
        }
        if (cpu_idle_until_vblank)
        {
            apu_advance_cycles((unsigned int)(27394 - cycles));
            cycles = 27394;
            cpu_idle_until_vblank = 0;
        }
    }
    n.ppu_status |= 0x80;
    if (n.ppu_ctrl & 0x80)
    {
        /* The current CPU instruction completes before NMI is sampled.
         * A $2002 poll in that window clears vblank and suppresses NMI,
         * behavior used by Bomberman's PPU synchronization routine. */
        cycles += cpu_run_step();
        if (n.ppu_status & 0x80)
        {
            cpu_nmi();
            cycles += 7;
            apu_advance_cycles(7);
        }
    }
    while (cycles < 29781 && n.active)
    {
        cycles += cpu_run_step();
    }
}

void nes550d_core_render_frame(void)
{
    if (!n.active) return;
    if (n.background_dirty)
    {
        if (n.ppu_mask & 0x08)
            render_background(n.background_opaque);
        else
        {
            memset(n.background_opaque, 0, sizeof(n.background_opaque));
            memset(n.framebuffer, ppu_read(0x3f00) & 0x3f,
                   sizeof(n.framebuffer));
        }
        memcpy(n.background_frame, n.framebuffer, sizeof(n.framebuffer));
        n.background_dirty = 0;
    }
    else
        memcpy(n.framebuffer, n.background_frame, sizeof(n.framebuffer));
    if (n.ppu_mask & 0x10) render_sprites(n.background_opaque);
}

void nes550d_core_run_frame(void)
{
    nes550d_core_run_cpu_frame();
    nes550d_core_render_frame();
}

const uint8_t *nes550d_core_framebuffer(void)
{
    return n.framebuffer;
}

void nes550d_core_render_audio(int16_t *samples, unsigned int count)
{
    static const uint8_t duty_high[4] = { 1, 2, 4, 6 };
    static const uint16_t dmc_rates[16] =
        { 428,380,340,320,286,254,226,214,190,160,142,128,106,85,72,54 };
    static uint16_t pulse_mix[31];
    static uint16_t tnd_mix[203];
    static int mixer_ready;
    unsigned int i, channel;
    uint32_t pulse_step[2] = { 0, 0 };
    uint32_t triangle_step = 0;
    uint32_t noise_limit = (uint32_t)n.noise_period * 48000u;
    if (!mixer_ready)
    {
        for (i = 0; i < 31; i++)
            pulse_mix[i] = (uint16_t)((1146240u * i) /
                                     (8128u + 100u * i));
        for (i = 0; i < 203; i++)
            tnd_mix[i] = (uint16_t)((1917480u * i) /
                                   (24329u + 100u * i));
        mixer_ready = 1;
    }
    for (channel = 0; channel < 2; channel++)
        if (n.pulse[channel].timer >= 8)
            /* Algebraically reduced to keep the exact NTSC ratio inside
             * 32 bits: CPU * 65536 / (16 * 48000 * (timer + 1)). */
            pulse_step[channel] = (uint32_t)(1789773u * 256u /
                (3000u * (n.pulse[channel].timer + 1u)));
    if (n.triangle_timer >= 2)
        /* CPU * 65536 / (32 * 48000 * (timer + 1)), reduced likewise. */
        triangle_step = (uint32_t)(1789773u * 128u /
            (3000u * (n.triangle_timer + 1u)));
    for (i = 0; i < count; i++)
    {
        unsigned int pulse_level = 0;
        unsigned int triangle_level = 0;
        unsigned int noise_level = 0;
        unsigned int dmc_level = n.dmc_output;
        int mixed;
        if (n.apu_enable & 0x10)
        {
            uint32_t limit = (uint32_t)dmc_rates[n.dmc_control & 15] * 48000u;
            n.dmc_phase += 1789773u;
            while (n.dmc_phase >= limit)
            {
                n.dmc_phase -= limit;
                if (!n.dmc_bits && n.dmc_bytes_remaining)
                {
                    n.dmc_shift = prg_read(n.dmc_address);
                    n.dmc_address = n.dmc_address == 0xffff ?
                                    0x8000 : (uint16_t)(n.dmc_address + 1);
                    n.dmc_bytes_remaining--;
                    n.dmc_bits = 8;
                    if (!n.dmc_bytes_remaining && (n.dmc_control & 0x40))
                        dmc_restart_sample();
                }
                if (n.dmc_bits)
                {
                    if (n.dmc_shift & 1)
                    {
                        if (n.dmc_output <= 125) n.dmc_output += 2;
                    }
                    else if (n.dmc_output >= 2) n.dmc_output -= 2;
                    n.dmc_shift >>= 1;
                    n.dmc_bits--;
                }
            }
            dmc_level = n.dmc_output;
        }
        for (channel = 0; channel < 2; channel++)
        {
            struct nes550d_apu_pulse *pulse = &n.pulse[channel];
            if ((n.apu_enable & (1u << channel)) && pulse->length &&
                pulse_step[channel] && pulse->timer >= 8 &&
                (!(pulse->sweep & 7) || apu_sweep_target(channel) <= 0x7ff))
            {
                pulse->phase += pulse_step[channel];
                unsigned int volume = pulse->control & 0x10 ?
                                      pulse->control & 15 : pulse->envelope;
                if (((pulse->phase >> 13) & 7) <
                    duty_high[pulse->control >> 6])
                    pulse_level += volume;
            }
        }
        if ((n.apu_enable & 4) && n.triangle_length && n.triangle_linear &&
            n.triangle_timer >= 2)
        {
            unsigned int phase;
            n.triangle_phase += triangle_step;
            phase = (n.triangle_phase >> 11) & 31;
            triangle_level = phase < 16 ? phase : 31 - phase;
        }
        if ((n.apu_enable & 8) && n.noise_length && n.noise_period)
        {
            n.noise_phase += 1789773u;
            while (n.noise_phase >= noise_limit)
            {
                unsigned int tap = n.noise_mode ? 6 : 1;
                unsigned int feedback = (n.noise_lfsr ^
                                         (n.noise_lfsr >> tap)) & 1;
                n.noise_lfsr = (n.noise_lfsr >> 1) | (feedback << 14);
                n.noise_phase -= noise_limit;
            }
            if (!(n.noise_lfsr & 1))
            {
                unsigned int volume = n.noise_control & 0x10 ?
                                      n.noise_control & 15 : n.noise_envelope;
                noise_level = volume;
            }
        }
        {
            unsigned int tnd_index = triangle_level * 3 + noise_level * 2 +
                                     dmc_level;
            mixed = pulse_mix[pulse_level] + tnd_mix[tnd_index];
            int filtered = mixed - n.audio_previous_input +
                           (n.audio_highpass * 255) / 256;
            n.audio_previous_input = mixed;
            n.audio_highpass = filtered;
            n.audio_lowpass += ((filtered - n.audio_lowpass) * 3) / 4;
            if (n.audio_lowpass > 12000) n.audio_lowpass = 12000;
            if (n.audio_lowpass < -12000) n.audio_lowpass = -12000;
            samples[i] = (int16_t)n.audio_lowpass;
        }
    }
}

const char *nes550d_core_error(void)
{
    return core_error_text;
}

unsigned int nes550d_core_controller_reads(void)
{
    return n.controller_reads;
}

unsigned int nes550d_core_controller_latches(void)
{
    return n.controller_latches;
}

unsigned int nes550d_core_last_latched_buttons(void)
{
    return n.last_latched_buttons;
}

unsigned int nes550d_core_observed_buttons(void)
{
    return n.observed_buttons;
}

unsigned int nes550d_core_state_checksum(void)
{
    unsigned int hash = 2166136261u;
    unsigned int i;
    const uint8_t *cpu = (const uint8_t *)&n.cpu;
    for (i = 0; i < sizeof(n.cpu); i++) { hash ^= cpu[i]; hash *= 16777619u; }
    for (i = 0; i < sizeof(n.ram); i++) { hash ^= n.ram[i]; hash *= 16777619u; }
    for (i = 0; i < sizeof(n.oam); i++) { hash ^= n.oam[i]; hash *= 16777619u; }
    return hash;
}

unsigned int nes550d_core_debug_ram(unsigned int address)
{
    return n.ram[address & 0x7ff];
}

unsigned int nes550d_core_debug_pc(void)
{
    return n.cpu.pc;
}

unsigned int nes550d_core_debug_start_checks(void)
{
    return n.debug_start_checks;
}

unsigned int nes550d_core_debug_return_address(void)
{
    uint8_t low = n.ram[0x100 | (uint8_t)(n.cpu.s + 1)];
    uint8_t high = n.ram[0x100 | (uint8_t)(n.cpu.s + 2)];
    return (unsigned int)((low | ((uint16_t)high << 8)) + 1);
}

unsigned int nes550d_core_debug_outer_return_address(void)
{
    uint8_t low = n.ram[0x100 | (uint8_t)(n.cpu.s + 3)];
    uint8_t high = n.ram[0x100 | (uint8_t)(n.cpu.s + 4)];
    return (unsigned int)((low | ((uint16_t)high << 8)) + 1);
}

unsigned int nes550d_core_debug_ppu_ctrl(void)
{
    return n.ppu_ctrl;
}

unsigned int nes550d_core_debug_ppu_mask(void)
{
    return n.ppu_mask;
}

unsigned int nes550d_core_debug_ppu_dirty(void)
{
    return n.background_dirty;
}

unsigned int nes550d_core_debug_ppu_scroll(void)
{
    return ((unsigned int)n.scroll_x << 8) | n.scroll_y;
}

unsigned int nes550d_core_debug_frame_scroll(void)
{
    return ((unsigned int)n.frame_scroll_x << 8) | n.frame_scroll_y;
}

unsigned int nes550d_core_debug_mmc3_split(void)
{
    return n.mmc3_split_scanline;
}

unsigned int nes550d_core_debug_dmc_control(void) { return n.dmc_control; }
unsigned int nes550d_core_debug_dmc_address(void) { return n.dmc_sample_address; }
unsigned int nes550d_core_debug_dmc_length(void) { return n.dmc_sample_length; }
unsigned int nes550d_core_debug_dmc_remaining(void)
{
    return n.dmc_bytes_remaining;
}
unsigned int nes550d_core_debug_dmc_output(void) { return n.dmc_output; }

void nes550d_core_reset(void)
{
    if (!n.prg_size) return;
    n.cpu.s = 0xfd;
    n.cpu.p = F_I | F_U;
    n.cpu.pc = read16(0xfffc);
    n.active = 1;
    n.background_dirty = 1;
    core_error_text = 0;
}

void nes550d_core_shutdown(void)
{
    n.active = 0;
    n.buttons = 0;
    n.apu_enable = 0;
}

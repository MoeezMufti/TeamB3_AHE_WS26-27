/*
 * regmap.h - Retro Maze system address map and register map.
 *
 * ONE shared file for all C code (drivers, tests, game). If a register
 * changes, change it here and in the IP's VHDL, nowhere else.
 *
 * The base addresses below are fixed by the team. Set exactly these values
 * in Vivado's Address Editor (or with the Tcl script in Talha's guide).
 * After exporting the hardware, check that xparameters.h shows the same
 * base addresses.
 *
 * Version 1.1 (PROPOSED - every owner please confirm):
 *   Offsets, register counts and bit fields are unchanged from v1.0.
 *   v1.1 only writes down conventions that were not defined before:
 *   shake sign, sync polarity, pixel-stream delay, irq type,
 *   sprite position/size, SFX sound 0, aud_sd level.
 *   See "Wires between IPs" below and the comments marked [v1.1].
 */
#ifndef REGMAP_H
#define REGMAP_H

#include <stdint.h>

/* ------------------------------------------------------------------ */
/* System address map                                                 */
/* ------------------------------------------------------------------ */
#define LOCAL_MEM_BASE      0x00000000u   /* 128 KB, MicroBlaze code + data */
#define GPIO_BASE           0x40000000u   /* catalog AXI GPIO: LEDs / buttons */
#define UART_BASE           0x40600000u   /* catalog AXI UART Lite           */
#define INTC_BASE           0x41200000u   /* catalog AXI Interrupt Controller*/
#define TIMER_BASE          0x41C00000u   /* catalog AXI Timer (stopwatch)   */
#define VIDEO_BASE          0x44A00000u   /* our Video IP    (16 registers)  */
#define VFX_BASE            0x44A10000u   /* our VFX IP      (8 registers)   */
#define SFX_BASE            0x44A20000u   /* our SFX IP      (4 registers)   */
#define KEYBOARD_BASE       0x44A30000u   /* our Keyboard IP (4 registers)   */

#define IRQ_VIDEO_VSYNC     0             /* interrupt controller input 0    */

/* ------------------------------------------------------------------ */
/* Wires between IPs (not AXI) - conventions [v1.1]                   */
/* ------------------------------------------------------------------ */
/*
 * Clock / reset: all IPs use only s00_axi_aclk (100 MHz) and
 *   s00_axi_aresetn (active low). The 25 MHz pixel rate is a clock
 *   enable inside the Video IP, never a second clock.
 *
 * Video timing: 640x480 @ 60 Hz, 800 x 525 total (one new pixel every
 *   4th clock cycle). One frame = 1,680,000 clock cycles = 16.8 ms.
 *
 * pix_hsync, pix_vsync: ACTIVE LOW, exactly as the monitor expects
 *   (hsync low for 96 pixels, vsync low for 2 lines). VFX passes them
 *   through unchanged apart from the delay below.
 *
 * pix_x, pix_y: coordinates of the pixel currently in pix_rgb.
 *   Valid only while pix_active = '1' (visible 640x480 area).
 *   pix_rgb is "0000..." outside the visible area.
 *
 * Pixel-stream delay: VFX may delay the stream to process it, but it
 *   MUST delay vga_r/g/b, vga_hs and vga_vs by the SAME number of clock
 *   cycles. Otherwise the picture shifts sideways against the syncs.
 *
 * shake_dx, shake_dy [3:0]: SIGNED two's complement, -8 .. +7 pixels.
 *   0 = no shake. Driven by VFX, read by Video, which shifts the whole
 *   picture (maze + sprites) by (dx, dy). VFX only changes the values
 *   at the start of a frame (vsync), so a frame is never torn.
 *
 * irq: LEVEL, ACTIVE HIGH. The Video IP sets it to '1' at the start of
 *   vblank (if VIDEO_CTRL_IRQ_EN is set) and holds it until the CPU
 *   writes 1 to VIDEO_IRQ_ACK. Interrupt controller input 0 must be
 *   configured as level-high.
 *
 * aud_sd: the Nexys A7 audio amplifier is ON only when AUD_SD = '1'.
 *   The real SFX IP drives aud_sd <= '1'. (The stub drives '0' = silent.)
 */

/* ------------------------------------------------------------------ */
/* Video IP                                                           */
/* ------------------------------------------------------------------ */
#define VIDEO_CTRL          0x00  /* W: bit0 output enable, bit1 vsync irq enable */
#define VIDEO_STATUS        0x04  /* R: bit0 in vblank, bits31:16 frame counter   */
#define VIDEO_IRQ_ACK       0x08  /* W: write 1 to clear the vsync interrupt      */
#define VIDEO_TILE_ADDR     0x0C  /* W: tile index 0..299 (row*20 + col)          */
#define VIDEO_TILE_DATA     0x10  /* W: tile type 0..15, stored at TILE_ADDR     */
#define VIDEO_PLAYER_POS    0x14  /* W: x bits9:0, y bits25:16, bit31 visible     */
#define VIDEO_ENEMY_POS(n)  (0x18 + 4 * (n))   /* W: n = 0..7, same format         */

/* [v1.1] Maze: 20 x 15 tiles of 32 x 32 pixels = 640 x 480.
 * [v1.1] Sprites (player, enemies) are 32 x 32 pixels, the size of a tile.
 *        (x, y) in *_POS is the sprite's TOP-LEFT pixel, in screen pixels
 *        (x 0..639, y 0..479). Tile (col, row) starts at (col*32, row*32).
 *        Positions take effect at the next frame (latched at vsync).     */
#define TILE_SIZE_PX        32
#define MAZE_COLS           20
#define MAZE_ROWS           15
#define SPRITE_SIZE_PX      32

#define VIDEO_CTRL_ENABLE   (1u << 0)
#define VIDEO_CTRL_IRQ_EN   (1u << 1)
#define VIDEO_POS(x, y, visible) \
    (((uint32_t)(x) & 0x3FFu) | (((uint32_t)(y) & 0x3FFu) << 16) | ((visible) ? (1u << 31) : 0u))

/* ------------------------------------------------------------------ */
/* VFX IP                                                             */
/* ------------------------------------------------------------------ */
#define VFX_TRIGGER         0x00  /* W: bit0 shake,1 flash,2 fade out,3 fade in,4 particles */
#define VFX_SHAKE_CFG       0x04  /* W: strength bits3:0, frames bits11:4          */
#define VFX_FLASH_CFG       0x08  /* W: colour bits11:0, frames bits19:12          */
#define VFX_FADE_CFG        0x0C  /* W: frames bits7:0                             */
#define VFX_PARTICLE_POS    0x10  /* W: x bits9:0, y bits25:16                     */
#define VFX_PARTICLE_COLOR  0x14  /* W: colour bits11:0                            */
#define VFX_STATUS          0x18  /* R: bit0 an effect is running                  */

/* [v1.1] Shake strength 0..15 is the maximum offset; VFX limits the
 *        actual shake_dx/dy to -8..+7. Colours are 12-bit RGB:
 *        bits11:8 red, 7:4 green, 3:0 blue (same as pix_rgb).           */

#define VFX_SHAKE           (1u << 0)
#define VFX_FLASH           (1u << 1)
#define VFX_FADE_OUT        (1u << 2)
#define VFX_FADE_IN         (1u << 3)
#define VFX_PARTICLES       (1u << 4)

/* ------------------------------------------------------------------ */
/* SFX IP                                                             */
/* ------------------------------------------------------------------ */
#define SFX_PLAY            0x00  /* W: sound number bits3:0, write starts it      */
#define SFX_VOLUME          0x04  /* W: master volume 0..15                        */
#define SFX_STATUS          0x08  /* R: bit0 a sound is playing                    */

/* [v1.1] Writing SFX_STOP (0) to SFX_PLAY stops the current sound.
 *        Writing a new sound while one plays stops the old one and starts
 *        the new one. Sound numbers 7..15 are unused (treated as stop). */
enum { SFX_STOP = 0, SFX_COIN = 1, SFX_BUMP = 2, SFX_DEATH = 3, SFX_UNLOCK = 4, SFX_CLEAR = 5, SFX_WIN = 6 };

/* ------------------------------------------------------------------ */
/* Keyboard IP                                                        */
/* ------------------------------------------------------------------ */
#define KBD_KEYS            0x00  /* R: one bit per held key (see below)           */
#define KBD_LAST_CODE       0x04  /* R: code bits7:0, bit8 release, bit9 extended  */
#define KBD_ERRORS          0x08  /* R: parity/framing error counter               */

#define KEY_W     (1u << 0)
#define KEY_A     (1u << 1)
#define KEY_S     (1u << 2)
#define KEY_D     (1u << 3)
#define KEY_UP    (1u << 4)
#define KEY_LEFT  (1u << 5)
#define KEY_DOWN  (1u << 6)
#define KEY_RIGHT (1u << 7)
#define KEY_ENTER (1u << 8)
#define KEY_R     (1u << 9)
#define KEY_ESC   (1u << 10)

/* ------------------------------------------------------------------ */
/* Register access (same as Xil_Out32 / Xil_In32 from xil_io.h)       */
/* ------------------------------------------------------------------ */
static inline void reg_write(uint32_t base, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(uintptr_t)(base + offset) = value;
}
static inline uint32_t reg_read(uint32_t base, uint32_t offset)
{
    return *(volatile uint32_t *)(uintptr_t)(base + offset);
}

#endif /* REGMAP_H */

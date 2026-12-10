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
/* Video IP                                                           */
/* ------------------------------------------------------------------ */
#define VIDEO_CTRL          0x00  /* W: bit0 output enable, bit1 vsync irq enable */
#define VIDEO_STATUS        0x04  /* R: bit0 in vblank, bits31:16 frame counter   */
#define VIDEO_IRQ_ACK       0x08  /* W: write 1 to clear the vsync interrupt      */
#define VIDEO_TILE_ADDR     0x0C  /* W: tile index 0..299 (row*20 + col)          */
#define VIDEO_TILE_DATA     0x10  /* W: tile type 0..15, stored at TILE_ADDR     */
#define VIDEO_PLAYER_POS    0x14  /* W: x bits9:0, y bits25:16, bit31 visible     */
#define VIDEO_ENEMY_POS(n)  (0x18 + 4 * (n))   /* W: n = 0..7, same format         */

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

enum { SFX_COIN = 1, SFX_BUMP = 2, SFX_DEATH = 3, SFX_UNLOCK = 4, SFX_CLEAR = 5, SFX_WIN = 6 };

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

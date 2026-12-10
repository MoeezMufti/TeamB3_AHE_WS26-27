/*
 * rtos_app.c - Lab 05 part C: FreeRTOS I/O controller (MicroBlaze + DDR2)
 *
 * Tasks (priority, stack words, trigger):
 *   input_task   3  256  every 20 ms : read switches, queue changes, mirror to LEDs
 *   display_task 3  256  every 2 ms  : multiplex 4 digits of the 7-segment display
 *   logger_task  2  256  queue event : store events in a ring buffer in DDR2
 *   shell_task   2  768  every 10 ms : UART line editor + commands
 *   monitor_task 1  512  every 5 s   : print statistics if enabled
 *   heartbeat    software timer 500 ms: toggle LED15
 *
 * Sync: queue g_q (input -> logger), mutex g_print_mx (UART output),
 *       critical section in led_update (read-modify-write of g_led + GPIO).
 *
 * ---------------------------------------------------------------------------
 * CHANGE LOG (deliverable 6) - all changes are marked with  // CHANGED:
 * ---------------------------------------------------------------------------
 * Hardware (Vivado, block design "system"):
 *  [H1] UART, GPIO0, GPIO1: s_axi_aclk / s_axi_aresetn connected to clk_out1
 *       (100 MHz) and the peripheral reset - validation reported them unclocked.
 *  [H2] UART, GPIO0, GPIO1 attached to the peripheral SmartConnect (axi_smc_1)
 *       -> addresses 0x4060_0000, 0x4000_0000, 0x4001_0000.
 *  [H3] Unused MIG port diff_clock_rtl removed; MIG sys_clk_i <- clk_out1
 *       (100 MHz), clk_ref_i <- clk_out2 (200 MHz).
 *  [H4] Board interface ports led_16bits, dip_switches_16bits,
 *       dual_seven_seg_led_disp, seven_seg_led_an and usb_uart created.
 *       Before, the GPIO/UART registers worked but had no FPGA pins
 *       (LEDs dark, no terminal output).
 *
 * FreeRTOS BSP (Vitis platform, domain freertos_microblaze_0):
 *  [B1] configUSE_PORT_OPTIMISED_TASK_SELECTION = 0.
 *       The optimised selection uses the MicroBlaze "clz" instruction, which
 *       only exists with C_USE_PCMP_INSTR = 1. Without it the scheduler chose
 *       an empty priority -> configASSERT in vTaskSwitchContext (tasks.c:3123).
 *  [B2] tick_rate 1000, total_heap_size 0x200000, use_timers, use_mutexes,
 *       xiltimer tick timer = axi_timer_0 (slide B.2).
 *
 * Linker script (src/lscript.ld):
 *  [L1] _STACK_SIZE 0x400 -> 0x4000. The MicroBlaze port reuses the main()
 *       stack as interrupt stack (pulISRStack = _stack), 1 KB is too small
 *       for 1000 tick interrupts per second plus nested BSP handlers.
 *
 * Source (this file):
 *  [S1] Base addresses verified against the Address Editor / xparameters.h.
 *  [S2] input_task uses vTaskDelayUntil -> exact 20 ms sampling period,
 *       independent of the time spent in the task body.
 *  [S3] Stack watermark guarded with INCLUDE_uxTaskGetStackHighWaterMark,
 *       prints "n/a" if the BSP does not provide the function.
 *  [S4] Shell ignores the LF after CR and handles backspace/DEL, so it works
 *       with PuTTY (local echo and local line editing forced off).
 * ---------------------------------------------------------------------------
 */
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "timers.h"
#include "xil_io.h"
#include "xil_printf.h"
#include "xparameters.h"

/* ---------- Base addresses: compare with xparameters.h / Address Editor ---------- */
// CHANGED: [S1] verified in the Address Editor (GPIO0 0x40000000, GPIO1 0x40010000, UART 0x40600000)
#define GPIO0_BASE 0x40000000u   /* ch1 switches, ch2 LEDs        */
#define GPIO1_BASE 0x40010000u   /* ch1 segments, ch2 anodes      */
#define UART_BASE  0x40600000u   /* AXI UART Lite                 */

#define GPIO_CH1   0x00
#define GPIO_CH2   0x08
#define GPIO_TRI2  0x0C

/* UART Lite registers */
#define UART_RX    0x00
#define UART_STAT  0x08
#define UART_RX_VALID 0x01

/* ---------- Log ring buffer in DDR2 ---------- */
#define LOG_ENTRIES 65536u       /* 65536 * 8 B = 512 KiB, needs heap 2 MiB */

typedef struct {
    u32 tick;
    u32 value;
} log_entry_t;                   /* 8 bytes */

static log_entry_t *g_log;       /* allocated with pvPortMalloc (heap in DDR2) */
static volatile u32 g_log_head;  /* next write index        */
static volatile u32 g_log_count; /* total events ever logged */

/* ---------- Shared state ---------- */
static QueueHandle_t     g_q;
static SemaphoreHandle_t g_print_mx;
static volatile u32 g_led;       /* shadow of the LED register */
static volatile u32 g_seg;       /* value shown on the display */
static volatile int g_mirror  = 1;
static volatile int g_monitor = 0;
static volatile u32 g_sw;

static TaskHandle_t h_input, h_display, h_logger, h_shell, h_monitor;

/* xil_printf is not thread safe: serialize with the mutex */
#define PRINT(...) do { \
        xSemaphoreTake(g_print_mx, portMAX_DELAY); \
        xil_printf(__VA_ARGS__); \
        xSemaphoreGive(g_print_mx); \
    } while (0)

static const u8 seg_pat[16] = {
    0xC0, 0xF9, 0xA4, 0xB0, 0x99, 0x92, 0x82, 0xF8,
    0x80, 0x90, 0x88, 0x83, 0xC6, 0xA1, 0x86, 0x8E };

/* Change only the bits in mask; atomic w.r.t. other tasks */
static void led_update(u32 mask, u32 value)
{
    taskENTER_CRITICAL();
    g_led = (g_led & ~mask) | (value & mask);
    Xil_Out32(GPIO0_BASE + GPIO_CH2, g_led);
    taskEXIT_CRITICAL();
}

/* ---------- Heartbeat software timer (runs in timer service task) ---------- */
static void heartbeat_cb(TimerHandle_t t)
{
    (void)t;
    led_update(1u << 15, ~g_led);              /* toggle LED15 */
}

/* ---------- input_task: sample switches every 20 ms ---------- */
static void input_task(void *arg)
{
    (void)arg;
    u32 last = 0xFFFFFFFFu;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        u32 sw = Xil_In32(GPIO0_BASE + GPIO_CH1) & 0xFFFF;
        g_sw = sw;
        if (sw != last) {
            log_entry_t e = { (u32)xTaskGetTickCount(), sw };
            xQueueSend(g_q, &e, 0);            /* timeout 0: never delay sampling */
            last = sw;
        }
        if (g_mirror)
            led_update(0x7FFF, sw);            /* LEDs 0..14, LED15 = heartbeat */
        // CHANGED: [S2] vTaskDelayUntil instead of vTaskDelay -> fixed 20 ms period
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(20));
    }
}

/* ---------- display_task: one digit every 2 ms ---------- */
static void display_task(void *arg)
{
    (void)arg;
    int d = 0;
    for (;;) {
        u32 nib = (g_seg >> (4 * d)) & 0xF;
        Xil_Out32(GPIO1_BASE + GPIO_CH2, 0xFF);                /* all off */
        Xil_Out32(GPIO1_BASE + GPIO_CH1, seg_pat[nib]);        /* pattern */
        Xil_Out32(GPIO1_BASE + GPIO_CH2, ~(1u << d) & 0xFF);   /* digit d on */
        d = (d + 1) & 3;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

/* ---------- logger_task: queue -> ring buffer in DDR2 ---------- */
static void logger_task(void *arg)
{
    (void)arg;
    log_entry_t e;
    for (;;) {
        if (xQueueReceive(g_q, &e, portMAX_DELAY) == pdPASS) {
            taskENTER_CRITICAL();
            g_log[g_log_head] = e;
            g_log_head = (g_log_head + 1) % LOG_ENTRIES;
            g_log_count++;
            taskEXIT_CRITICAL();
        }
    }
}

/* ---------- helpers ---------- */
static int parse_hex(const char *s, u32 *out)
{
    u32 v = 0;
    int n = 0;
    while (*s == ' ') s++;
    while (*s) {
        char c = *s++;
        if      (c >= '0' && c <= '9') v = (v << 4) | (u32)(c - '0');
        else if (c >= 'a' && c <= 'f') v = (v << 4) | (u32)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v = (v << 4) | (u32)(c - 'A' + 10);
        else if (c == ' ') break;
        else return 0;
        n++;
    }
    if (n == 0) return 0;
    *out = v;
    return 1;
}

// CHANGED: [S3] guarded: prints n/a if the BSP has no uxTaskGetStackHighWaterMark
static void print_stack(const char *name, TaskHandle_t h)
{
#if (INCLUDE_uxTaskGetStackHighWaterMark == 1)
    PRINT("%s %d", name, (int)uxTaskGetStackHighWaterMark(h));
#else
    (void)h;
    PRINT("%s n/a", name);
#endif
}

static void print_stats(void)
{
    PRINT("uptime %d ticks, heap free %d bytes (minimum %d), log %d entries\r\n",
          (int)xTaskGetTickCount(), (int)xPortGetFreeHeapSize(),
          (int)xPortGetMinimumEverFreeHeapSize(), (int)g_log_count);
    PRINT("stack free (words): ");
    print_stack("input",   h_input);   PRINT(", ");
    print_stack("display", h_display); PRINT(", ");
    print_stack("logger",  h_logger);  PRINT(", ");
    print_stack("shell",   h_shell);   PRINT(", ");
    print_stack("monitor", h_monitor); PRINT("\r\n");
}

static void print_log(void)
{
    u32 count, head;
    taskENTER_CRITICAL();
    count = g_log_count;
    head  = g_log_head;
    taskEXIT_CRITICAL();

    u32 n = count < 10 ? count : 10;
    for (u32 i = 0; i < n; i++) {
        u32 idx = (head + LOG_ENTRIES - 1 - i) % LOG_ENTRIES;   /* newest first */
        PRINT("tick %d: switches %04x\r\n", (int)g_log[idx].tick, (unsigned)g_log[idx].value);
    }
    PRINT("%d entries in total\r\n", (int)count);
}

static void run_command(char *line)
{
    u32 v;
    if (strcmp(line, "help") == 0) {
        PRINT("help | led <hex> | sw | seg <hex> | mirror on/off | log [clear] | stats | monitor on/off\r\n");
    } else if (strncmp(line, "led ", 4) == 0) {
        if (parse_hex(line + 4, &v)) { g_mirror = 0; led_update(0x7FFF, v); }
        else PRINT("usage: led <hex>\r\n");
    } else if (strcmp(line, "sw") == 0) {
        PRINT("switches: %04x\r\n", (unsigned)g_sw);
    } else if (strncmp(line, "seg ", 4) == 0) {
        if (parse_hex(line + 4, &v)) g_seg = v & 0xFFFF;
        else PRINT("usage: seg <hex>\r\n");
    } else if (strcmp(line, "mirror on") == 0) {
        g_mirror = 1;
    } else if (strcmp(line, "mirror off") == 0) {
        g_mirror = 0;
    } else if (strcmp(line, "log") == 0) {
        print_log();
    } else if (strcmp(line, "log clear") == 0) {
        taskENTER_CRITICAL();
        g_log_head = 0; g_log_count = 0;
        taskEXIT_CRITICAL();
        PRINT("log cleared\r\n");
    } else if (strcmp(line, "stats") == 0) {
        print_stats();
    } else if (strcmp(line, "monitor on") == 0) {
        g_monitor = 1;
    } else if (strcmp(line, "monitor off") == 0) {
        g_monitor = 0;
    } else if (line[0] != '\0') {
        PRINT("unknown command, type help\r\n");
    }
}

/* ---------- shell_task: poll UART every 10 ms ---------- */
static void shell_task(void *arg)
{
    (void)arg;
    char line[64];
    int len = 0;
    PRINT("FreeRTOS I/O controller\r\n> ");
    for (;;) {
        while (Xil_In32(UART_BASE + UART_STAT) & UART_RX_VALID) {
            char c = (char)Xil_In32(UART_BASE + UART_RX);
            if (c == '\r' || c == '\n') {
                // CHANGED: [S4] ignore LF after CR (PuTTY / CRLF terminals)
                if (c == '\n' && len == 0) continue;   /* ignore LF after CR */
                PRINT("\r\n");
                line[len] = '\0';
                run_command(line);
                len = 0;
                PRINT("> ");
            } else if ((c == '\b' || c == 0x7F) && len > 0) {
                len--;
                PRINT("\b \b");                         /* erase on screen */
            } else if (c >= ' ' && len < (int)sizeof(line) - 1) {
                line[len++] = c;
                PRINT("%c", c);                          /* echo */
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* ---------- monitor_task: statistics every 5 s ---------- */
static void monitor_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        if (g_monitor) print_stats();
    }
}

/* ---------- FreeRTOS hooks (delete if the BSP already defines them) ---------- */
void vApplicationStackOverflowHook(TaskHandle_t t, char *name)
{
    (void)t;
    xil_printf("\r\nstack overflow in %s\r\n", name);
    taskDISABLE_INTERRUPTS();
    for (;;);
}

void vApplicationMallocFailedHook(void)
{
    xil_printf("\r\nmalloc failed\r\n");
    taskDISABLE_INTERRUPTS();
    for (;;);
}

int main(void)
{
    Xil_Out32(GPIO1_BASE + GPIO_TRI2, 0x00);   /* outputs (fixed in HW anyway) */
    Xil_Out32(GPIO1_BASE + 0x04, 0x00);
    g_led = 0;
    Xil_Out32(GPIO0_BASE + GPIO_CH2, 0);

    g_log      = pvPortMalloc(LOG_ENTRIES * sizeof(log_entry_t));
    g_q        = xQueueCreate(16, sizeof(log_entry_t));
    g_print_mx = xSemaphoreCreateMutex();
    if (g_log == NULL || g_q == NULL || g_print_mx == NULL) {
        xil_printf("allocation failed\r\n");
        for (;;);
    }

    /* NOTE: with [B1] (no port-optimised selection) and [L1] (16 KB ISR stack)
     * all five tasks and the timer task run without assert. */
    xTaskCreate(input_task,   "input",   256, NULL, 3, &h_input);
    xTaskCreate(display_task, "display", 256, NULL, 3, &h_display);
    xTaskCreate(logger_task,  "logger",  256, NULL, 2, &h_logger);
    xTaskCreate(shell_task,   "shell",   768, NULL, 2, &h_shell);
    xTaskCreate(monitor_task, "monitor", 512, NULL, 1, &h_monitor);

    TimerHandle_t hb = xTimerCreate("heartbeat", pdMS_TO_TICKS(500), pdTRUE, NULL, heartbeat_cb);
    if (hb != NULL) xTimerStart(hb, 0);

    vTaskStartScheduler();                     /* never returns */
    for (;;);
}

/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * DEBUG: record a fatal error, or where the CPU is stuck if boot never
 * completes, in RAM that survives a reset, then reboot into BOOTSEL. Flashing a
 * firmware that boots (with this also enabled) prints the record over the log.
 *
 * The record lives just above the 4 byte boot mode retention area at the start
 * of SRAM, which the bootrom leaves alone. The board's sram0 must be moved up
 * to make room (see the BUILD_ASSERT below).
 */

#include <string.h>

#include <cmsis_core.h>
#include <zephyr/devicetree.h>
#include <zephyr/fatal.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/kernel_structs.h>

#include <pico/bootrom.h>

LOG_MODULE_REGISTER(cyw43_crash_record, LOG_LEVEL_INF);

#define RECORD_ADDR 0x20000010
#define RECORD_MAGIC 0x48535243 /* "CRSH" */
#define NUM_SAMPLES 8
#define NUM_STACK_WORDS 48
#define NUM_MSP_WORDS 32
/* RAM just below and into _kernel, where the HCI rx buffer and bus state live */
#define NUM_KERNEL_WORDS 96
#define KERNEL_WORDS_BEFORE 88

#define RECORD_SRAM_START 0x20000000
#define RECORD_SRAM_END (0x20000000 + 264 * 1024)

enum record_kind {
    RECORD_FATAL = 1,
    RECORD_HANG = 2,
};

struct crash_record {
    uint32_t magic;
    uint32_t kind;
    uint32_t reason;
    uint32_t pc;
    uint32_t lr;
    uint32_t xpsr;
    uint32_t uptime_ms;
    uint32_t thread;
    char thread_name[16];
    uint32_t sample_pc[NUM_SAMPLES];
    uint32_t sample_lr[NUM_SAMPLES];
    uint32_t sample_icsr[NUM_SAMPLES];
    /* The faulting thread's stack from PSP, for a backtrace */
    uint32_t psp;
    uint32_t stack[NUM_STACK_WORDS];
    /* The handler stack, which holds the frame if the fault hit an ISR */
    uint32_t msp;
    uint32_t msp_stack[NUM_MSP_WORDS];
    uint32_t kernel_window_addr;
    uint32_t kernel_window[NUM_KERNEL_WORDS];
    uint32_t checksum;
};

BUILD_ASSERT(DT_REG_ADDR(DT_CHOSEN(zephyr_sram)) >= RECORD_ADDR + sizeof(struct crash_record),
             "Move sram0 up to make room for the crash record");

#define record ((volatile struct crash_record *)RECORD_ADDR)

static struct crash_record last;
static bool last_valid;
static bool boot_done;
static int sample_count;

static uint32_t record_checksum(const volatile struct crash_record *r) {
    const volatile uint32_t *w = (const volatile uint32_t *)r;
    uint32_t sum = 0x12345678;

    for (size_t i = 0; i < offsetof(struct crash_record, checksum) / 4; i++) {
        sum = (sum << 5 | sum >> 27) ^ w[i];
    }
    return sum;
}

static bool in_sram(uint32_t addr, size_t len) {
    return addr >= RECORD_SRAM_START && addr % 4 == 0 && addr + len <= RECORD_SRAM_END;
}

static void record_thread(void) {
    struct k_thread *thread = k_current_get();
    const char *name = k_thread_name_get(thread);

    record->thread = (uint32_t)thread;
    for (size_t i = 0; i < sizeof(record->thread_name); i++) {
        record->thread_name[i] = (name != NULL) ? name[i] : '\0';
        if (record->thread_name[i] == '\0') {
            break;
        }
    }
}

static FUNC_NORETURN void record_and_reboot(void) {
    record->uptime_ms = k_uptime_get_32();
    record->magic = RECORD_MAGIC;
    record->checksum = record_checksum(record);

    reset_usb_boot(0, 0);
    CODE_UNREACHABLE;
}

void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf) {
    unsigned int key = irq_lock();

    ARG_UNUSED(key);

    memset((void *)record, 0, sizeof(*record));
    record->kind = RECORD_FATAL;
    record->reason = reason;
    if (esf != NULL) {
        record->pc = esf->basic.pc;
        record->lr = esf->basic.lr;
        record->xpsr = esf->basic.xpsr;
    }

    /*
     * On ARMv6-M the esf passed here is a copy on the interrupt stack, so take
     * the faulting thread's own stack from PSP: its hardware exception frame
     * (8 words, pc at [6]) followed by its callers' frames.
     */
    const uint32_t *psp = (const uint32_t *)__get_PSP();

    record->psp = (uint32_t)psp;

    /* Reading outside SRAM here would fault again and lock up before the reboot */
    if (in_sram((uint32_t)psp, sizeof(record->stack))) {
        for (int i = 0; i < NUM_STACK_WORDS; i++) {
            record->stack[i] = psp[i];
        }
    }

    const uint32_t *msp = (const uint32_t *)__get_MSP();

    record->msp = (uint32_t)msp;
    if (in_sram((uint32_t)msp, sizeof(record->msp_stack))) {
        for (int i = 0; i < NUM_MSP_WORDS; i++) {
            record->msp_stack[i] = msp[i];
        }
    }

    /* Computed as an address, since the window deliberately starts before _kernel */
    const uint32_t *window =
        (const uint32_t *)((uintptr_t)&_kernel - KERNEL_WORDS_BEFORE * sizeof(uint32_t));

    record->kernel_window_addr = (uint32_t)window;

    if (in_sram((uint32_t)window, sizeof(record->kernel_window))) {
        for (int i = 0; i < NUM_KERNEL_WORDS; i++) {
            record->kernel_window[i] = window[i];
        }
    }
    record_thread();
    record_and_reboot();
}

/* Runs in the timer ISR: sample the interrupted thread's stacked PC and LR */
static void hang_sample(struct k_timer *timer) {
    const uint32_t *frame = (const uint32_t *)__get_PSP();

    if (boot_done) {
        k_timer_stop(timer);
        return;
    }

    if (sample_count == 0) {
        memset((void *)record, 0, sizeof(*record));
        record->kind = RECORD_HANG;
        record_thread();
    }

    record->sample_pc[sample_count] = frame[6];
    record->sample_lr[sample_count] = frame[5];
    record->sample_icsr[sample_count] = SCB->ICSR;

    if (++sample_count == NUM_SAMPLES) {
        record->pc = frame[6];
        record->lr = frame[5];
        record->xpsr = frame[7];
        record_and_reboot();
    }
}

static K_TIMER_DEFINE(hang_timer, hang_sample, NULL);

static void report(struct k_work *work) {
    if (last_valid) {
        LOG_ERR("CRASH RECORD: %s, reason %u, after %u ms",
                last.kind == RECORD_FATAL ? "FATAL ERROR" : "HANG (boot not finished)",
                last.reason, last.uptime_ms);
        LOG_ERR("  thread %p '%s'", (void *)last.thread, last.thread_name);
        LOG_ERR("  pc 0x%08x lr 0x%08x xpsr 0x%08x", last.pc, last.lr, last.xpsr);
        if (last.kind == RECORD_FATAL) {
            LOG_ERR("  psp 0x%08x", last.psp);
        }
        for (int i = 0; i < NUM_STACK_WORDS && last.kind == RECORD_FATAL; i += 4) {
            LOG_ERR("  stack +%02x: %08x %08x %08x %08x", i * 4, last.stack[i], last.stack[i + 1],
                    last.stack[i + 2], last.stack[i + 3]);
        }
        if (last.kind == RECORD_FATAL) {
            LOG_ERR("  msp 0x%08x", last.msp);
        }
        for (int i = 0; i < NUM_MSP_WORDS && last.kind == RECORD_FATAL; i += 4) {
            LOG_ERR("  msp +%02x: %08x %08x %08x %08x", i * 4, last.msp_stack[i],
                    last.msp_stack[i + 1], last.msp_stack[i + 2], last.msp_stack[i + 3]);
        }
        for (int i = 0; i < NUM_KERNEL_WORDS && last.kind == RECORD_FATAL; i += 4) {
            LOG_ERR("  ram 0x%08x: %08x %08x %08x %08x",
                    last.kernel_window_addr + i * 4,
                    last.kernel_window[i], last.kernel_window[i + 1], last.kernel_window[i + 2],
                    last.kernel_window[i + 3]);
        }
        for (int i = 0; i < NUM_SAMPLES && last.kind == RECORD_HANG; i++) {
            LOG_ERR("  sample %d: pc 0x%08x lr 0x%08x icsr 0x%08x", i, last.sample_pc[i],
                    last.sample_lr[i], last.sample_icsr[i]);
        }
    } else {
        LOG_INF("No crash record");
    }

    k_work_schedule(k_work_delayable_from_work(work), K_SECONDS(5));
}

static K_WORK_DELAYABLE_DEFINE(report_work, report);

static int crash_record_early_init(void) {
    /* Take the previous record, if any, and clear it so it is only reported once */
    if (record->magic == RECORD_MAGIC && record->checksum == record_checksum(record)) {
        memcpy(&last, (const void *)record, sizeof(last));
        last_valid = true;
    }
    record->magic = 0;

    return 0;
}

SYS_INIT(crash_record_early_init, PRE_KERNEL_1, 0);

static int crash_record_arm(void) {
    k_timer_start(&hang_timer, K_SECONDS(5), K_MSEC(50));
    return 0;
}

SYS_INIT(crash_record_arm, POST_KERNEL, 0);

static int crash_record_boot_done(void) {
    boot_done = true;

#if defined(CONFIG_INIT_STACKS) && defined(CONFIG_THREAD_STACK_INFO)
    /* Runs on the main thread, after every other init including bt_enable() */
    size_t unused;

    if (k_thread_stack_space_get(k_current_get(), &unused) == 0) {
        LOG_ERR("main stack: %u of %u bytes used", CONFIG_MAIN_STACK_SIZE - unused,
                CONFIG_MAIN_STACK_SIZE);
    }
#endif

    k_work_schedule(&report_work, K_SECONDS(3));
    return 0;
}

SYS_INIT(crash_record_boot_done, APPLICATION, 99);

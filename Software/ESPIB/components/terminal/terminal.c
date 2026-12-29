/*
 * Commands of the Prologix GPIB-USB controllers. A line that starts with ++ is
 * a command, everything else goes to the selected device. ESC before CR, LF,
 * ESC or + sends the character itself.
 *
 * Differences: + is only special at the start of a line, ++read always ends at
 * EOI, and the settings are not saved. Device mode is missing. ++verbose, ++log,
 * ++lines and the commands of the application are additions.
 *
 * Programs expect that failed operations stay silent, so errors are reported
 * only with ++verbose 1.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gpib.h"
#include "gpib_lock.h"
#include "port.h"
#include "sdkconfig.h"
#include "terminal.h"

#define TASK_PRIO        6          /* below the network */
#define TASK_CORE        0
#define STACK_SIZE       4096
#define LINE_SIZE        2048       /* longer data is sent in several parts */
#define BUS_WAIT_MS      3000       /* for a lock or for jobs of other clients */
#define SEND_TIMEOUT_MS  3000       /* per byte */
#define HOST_TIMEOUT_MS  1000
#define POLL_MS          100
#define SAD_BASE         96         /* Prologix writes secondary address 0 as 96 */

#define ESC     0x1B
#define CTRL_C  0x03

static struct {
    int mode, automatic, eoi, eos, eot_enable, eot_char, read_tmo_ms, savecfg, verbose, log;
} s_cfg = { .mode = 1, .eoi = 1, .read_tmo_ms = 1000 };

static gpib_lock_t s_device = { .addr = { GPIB_NO_ADDR, GPIB_NO_ADDR } };
static gpib_lock_t s_bus = { .addr = { GPIB_NO_ADDR, GPIB_NO_ADDR } };

/* ------------------------------------------------------------------ output */

void terminal_reply(const char *format, ...)
{
    char buf[128];
    va_list args;

    va_start(args, format);
    int n = vsnprintf(buf, sizeof(buf) - 2, format, args);
    va_end(args);
    if (n > (int)sizeof(buf) - 3) {
        n = sizeof(buf) - 3;
    }
    memcpy(buf + n, "\r\n", 2);
    port_write(buf, n + 2, HOST_TIMEOUT_MS);
}

static void error(const char *text)
{
    if (s_cfg.verbose) {
        terminal_reply("error: %s", text);
    }
}

static int log_output(const char *format, va_list args)
{
    int n = 0;

    if (s_cfg.log) {
        char buf[160];
        va_list copy;

        va_copy(copy, args);
        n = vsnprintf(buf, sizeof(buf) - 1, format, copy);
        va_end(copy);
        if (n > (int)sizeof(buf) - 2) {
            n = sizeof(buf) - 2;
        }
        if (n > 0 && buf[n - 1] == '\n') {
            buf[n - 1] = '\r';
            buf[n++] = '\n';
        }
        if (n > 0) {
            port_write(buf, n, 0);      /* never delays the task that logs */
        }
    }
#if !CONFIG_TERMINAL_UART
    n = vprintf(format, args);
#endif
    return n;
}

/* ------------------------------------------------------------------- input */

static uint8_t s_in[256];
static size_t  s_in_pos, s_in_len;

static uint8_t next_byte(void)
{
    while (s_in_pos == s_in_len) {
        s_in_pos = 0;
        s_in_len = port_read(s_in, sizeof(s_in), 1000);
    }
    return s_in[s_in_pos++];
}

/* Ctrl-C typed by hand while an operation is running. What was typed before it is discarded. */
static bool interrupted(void)
{
    if (!s_cfg.verbose) {
        return false;       /* could be data of a program */
    }
    if (s_in_pos == s_in_len) {
        s_in_pos = 0;
        s_in_len = port_read(s_in, sizeof(s_in), 0);
    }
    const uint8_t *p = memchr(s_in + s_in_pos, CTRL_C, s_in_len - s_in_pos);
    if (p) {
        s_in_pos = p + 1 - s_in;
    }
    return p != NULL;
}

/* --------------------------------------------------------------------- bus */

static bool wait_lock(gpib_lock_t *lock, bool acquire, int64_t deadline_us)
{
    while (!gpib_lock_try(lock, acquire, true)) {
        if (interrupted() || esp_timer_get_time() >= deadline_us) {
            gpib_lock_give_up(lock);
            error("locked by another client");
            return false;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(POLL_MS));
    }
    return true;
}

static int64_t bus_deadline(void)
{
    return esp_timer_get_time() + BUS_WAIT_MS * 1000LL;
}

static bool run(gpib_lock_t *lock, gpib_job_t *job, uint32_t byte_timeout_ms)
{
    static const char *const errors[] = {
        [GPIB_ERR_TIMEOUT]       = "timeout",
        [GPIB_ERR_CANCELLED]     = "stopped",
        [GPIB_ERR_NO_LISTENER]   = "no device at this address",
        [GPIB_ERR_NOT_SUPPORTED] = "not supported",
    };

    if (lock == &s_device && lock->addr.pad == GPIB_NO_ADDR) {
        error("no device selected, use ++addr");
        return false;
    }
    job->addr = lock->addr;
    job->byte_timeout_ms = byte_timeout_ms;
    job->deadline_us = bus_deadline();
    if (!wait_lock(lock, false, job->deadline_us)) {
        return false;
    }
    gpib_submit(job);
    while (!gpib_wait(job, POLL_MS)) {
        if (interrupted()) {
            gpib_cancel(job);
        }
    }
    if (job->status != GPIB_OK) {
        error(errors[job->status]);
    }
    return job->status == GPIB_OK;
}

static bool run_simple(gpib_lock_t *lock, gpib_op_t op)
{
    gpib_job_t job = { .op = op };

    return run(lock, &job, SEND_TIMEOUT_MS);
}

static bool send(const uint8_t *data, size_t len, bool eoi)
{
    gpib_job_t job = { .op = GPIB_SEND, .tx = data, .tx_len = len, .eoi = eoi };

    return run(&s_device, &job, SEND_TIMEOUT_MS);
}

/* Up to EOI or term_char. The lock keeps the parts of a long message together. */
static void receive(int term_char)
{
    static uint8_t buf[2048];
    gpib_job_t job;
    bool ok, host = true;

    if (!wait_lock(&s_device, true, bus_deadline())) {
        return;
    }
    do {
        job = (gpib_job_t){ .op = GPIB_RECEIVE, .rx = buf, .rx_cap = sizeof(buf),
                            .term_char = term_char };
        ok = run(&s_device, &job, s_cfg.read_tmo_ms);
        if (job.count > 0) {
            host = port_write(buf, job.count, HOST_TIMEOUT_MS);
        }
    } while (ok && host && job.end == GPIB_END_COUNT);
    gpib_lock_release(&s_device);

    if (ok && host && (job.end & GPIB_END_EOI) && s_cfg.eot_enable) {
        port_write(&(uint8_t){ (uint8_t)s_cfg.eot_char }, 1, HOST_TIMEOUT_MS);
    }
}

/* ---------------------------------------------------------------- commands */

static bool parse_int(const char *s, int min, int max, int *value)
{
    char *end;
    long v = strtol(s, &end, 10);

    if (end == s || *end != '\0' || v < min || v > max) {
        return false;
    }
    *value = (int)v;
    return true;
}

/* <primary> [<secondary>], the latter as 0-30 or 96-126 */
static bool parse_addr(int argc, char **argv, gpib_addr_t *addr)
{
    int pad, sad = GPIB_NO_ADDR;

    if (!parse_int(argv[0], 0, 30, &pad)) {
        return false;
    }
    if (argc == 2 && !parse_int(argv[1], 0, 30, &sad)) {
        if (!parse_int(argv[1], SAD_BASE, SAD_BASE + 30, &sad)) {
            return false;
        }
        sad -= SAD_BASE;
    }
    *addr = (gpib_addr_t){ .pad = (int8_t)pad, .sad = (int8_t)sad };
    return true;
}

/* All commands return false if the arguments are wrong. */

static bool cmd_addr(int argc, char **argv)
{
    const gpib_addr_t *a = &s_device.addr;

    if (argc > 0) {
        return parse_addr(argc, argv, &s_device.addr);
    }
    if (a->pad == GPIB_NO_ADDR) {
        terminal_reply("none");
    } else if (a->sad == GPIB_NO_ADDR) {
        terminal_reply("%d", a->pad);
    } else {
        terminal_reply("%d %d", a->pad, a->sad + SAD_BASE);
    }
    return true;
}

static bool cmd_read(int argc, char **argv)
{
    int term_char = -1;

    if (argc == 1 && strcmp(argv[0], "eoi") != 0 && !parse_int(argv[0], 0, 255, &term_char)) {
        return false;
    }
    receive(term_char);
    return true;
}

static bool cmd_spoll(int argc, char **argv)
{
    gpib_addr_t selected = s_device.addr;
    gpib_job_t job = { .op = GPIB_SERIAL_POLL };

    if (argc > 0 && !parse_addr(argc, argv, &s_device.addr)) {
        return false;
    }
    if (run(&s_device, &job, s_cfg.read_tmo_ms)) {
        terminal_reply("%d", job.stb);
    }
    s_device.addr = selected;
    return true;
}

static bool cmd_clr(int argc, char **argv)
{
    run_simple(&s_device, GPIB_CLEAR);
    return true;
}

static bool cmd_trg(int argc, char **argv)
{
    run_simple(&s_device, GPIB_TRIGGER);
    return true;
}

static bool cmd_loc(int argc, char **argv)
{
    run_simple(&s_device, GPIB_LOCAL);
    return true;
}

static bool cmd_llo(int argc, char **argv)
{
    run_simple(&s_device, GPIB_REMOTE);
    return true;
}

static bool cmd_ifc(int argc, char **argv)
{
    run_simple(&s_bus, GPIB_PULSE_IFC);
    return true;
}

static bool cmd_srq(int argc, char **argv)
{
    terminal_reply("%d", gpib_srq());
    return true;
}

static bool cmd_ver(int argc, char **argv)
{
    terminal_reply("ESPIB GPIB-USB controller, Prologix compatible, version %s",
          esp_app_get_description()->version);
    return true;
}

static bool cmd_rst(int argc, char **argv)
{
    esp_restart();
}

#if CONFIG_GPIB_LINE_TEST
static bool cmd_lines(int argc, char **argv)
{
    char *end = "";
    gpib_job_t job = { .op = GPIB_LINES, .value = argc == 1 ? strtoul(argv[0], &end, 16) : 0 };

    if (argc != 1 || *end != '\0' || job.value > 0xFFFF) {
        return false;
    }
    if (run(&s_bus, &job, SEND_TIMEOUT_MS)) {
        terminal_reply("%04lx", (unsigned long)job.value);
    }
    return true;
}
#endif

static bool cmd_help(int argc, char **argv);

static const struct {
    const char *name;
    int         max_args;
    bool      (*run)(int argc, char **argv);
    const char *help;
} commands[] = {
    { "addr",  2, cmd_addr,  "[pad [sad]]    select the device" },
    { "read",  1, cmd_read,  "[eoi | char]   read until EOI, or until this character (decimal)" },
    { "clr",   0, cmd_clr,   "               device clear" },
    { "trg",   0, cmd_trg,   "               trigger" },
    { "spoll", 2, cmd_spoll, "[pad [sad]]    serial poll" },
    { "srq",   0, cmd_srq,   "               state of the SRQ line" },
    { "loc",   0, cmd_loc,   "               local control" },
    { "llo",   0, cmd_llo,   "               lock the front panel" },
    { "ifc",   0, cmd_ifc,   "               reset the bus interface of all devices" },
    { "ver",   0, cmd_ver,   "               version" },
    { "rst",   0, cmd_rst,   "               restart, also disconnects network clients" },
    { "help",  0, cmd_help,  "               this list" },
#if CONFIG_GPIB_LINE_TEST
    { "lines", 1, cmd_lines, "<hex>          assert exactly these lines" },
#endif
};

/* Without an argument, the value is returned. */
static const struct {
    const char *name;
    int        *value;
    int         min, max;
    const char *help;
} settings[] = {
    { "auto",        &s_cfg.automatic,   0, 1,     "read after every line that was sent" },
    { "eoi",         &s_cfg.eoi,         0, 1,     "assert EOI with the last byte" },
    { "eos",         &s_cfg.eos,         0, 3,     "append to sent data: 0 CR LF, 1 CR, 2 LF, 3 none" },
    { "eot_enable",  &s_cfg.eot_enable,  0, 1,     "append eot_char when EOI was received" },
    { "eot_char",    &s_cfg.eot_char,    0, 255,   "its character code" },
    { "read_tmo_ms", &s_cfg.read_tmo_ms, 1, 60000, "time per byte for read and spoll" },
    { "verbose",     &s_cfg.verbose,     0, 1,     "for use by hand: echo, errors, Ctrl-C stops" },
    { "log",         &s_cfg.log,         0, 1,     "log output on this port" },
    { "mode",        &s_cfg.mode,        1, 1,     "controller" },
    { "savecfg",     &s_cfg.savecfg,     0, 0,     "settings are never saved" },
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const terminal_command_t *s_added[4];
static atomic_size_t             s_n_added;

void terminal_add_command(const terminal_command_t *command)
{
    size_t n = atomic_load(&s_n_added);

    assert(n < COUNT(s_added));
    s_added[n] = command;
    atomic_store(&s_n_added, n + 1);
}

/* Returns the arguments if line calls this command, otherwise NULL. */
static char *match(char *line, const char *name)
{
    size_t n = strlen(name);

    if (strncmp(line, name, n) != 0 || (line[n] != '\0' && line[n] != ' ')) {
        return NULL;
    }
    return line[n] == ' ' ? line + n + 1 : line + n;
}

static bool cmd_help(int argc, char **argv)
{
    for (size_t i = 0; i < COUNT(commands); i++) {
        terminal_reply("++%-6s%s", commands[i].name, commands[i].help);
    }
    for (size_t i = 0; i < COUNT(settings); i++) {
        terminal_reply("++%-12s[%d-%d] %s", settings[i].name, settings[i].min, settings[i].max,
              settings[i].help);
    }
    for (size_t i = 0; i < atomic_load(&s_n_added); i++) {
        terminal_reply("++%-6s%s", s_added[i]->name, s_added[i]->help);
    }
    return true;
}

static void command(char *line)
{
    char *argv[4], *save;
    int argc = 0;

    for (size_t i = 0; i < atomic_load(&s_n_added); i++) {
        char *args = match(line, s_added[i]->name);
        if (args) {
            if (!s_added[i]->run(args)) {
                error("wrong argument, see ++help");
            }
            return;
        }
    }
    for (char *t = strtok_r(line, " \t", &save); t && argc < (int)COUNT(argv);
         t = strtok_r(NULL, " \t", &save)) {
        argv[argc++] = t;
    }
    for (size_t i = 0; argc > 0 && i < COUNT(commands); i++) {
        if (strcmp(argv[0], commands[i].name) == 0) {
            if (argc - 1 > commands[i].max_args || !commands[i].run(argc - 1, argv + 1)) {
                error("wrong argument, see ++help");
            }
            return;
        }
    }
    for (size_t i = 0; argc > 0 && i < COUNT(settings); i++) {
        if (strcmp(argv[0], settings[i].name) == 0) {
            if (argc == 1) {
                terminal_reply("%d", *settings[i].value);
            } else if (argc != 2 || !parse_int(argv[1], settings[i].min, settings[i].max,
                                               settings[i].value)) {
                error("wrong argument, see ++help");
            }
            return;
        }
    }
    terminal_reply("Unrecognized command");
}

/* ------------------------------------------------------------------- lines */

static struct {
    uint8_t data[LINE_SIZE + 2];    /* room for the terminator */
    size_t  len;
    size_t  plus;       /* + characters at the start, 2 = command */
    bool    escaped;    /* the next character is data */
    bool    partial;    /* the first part has already been sent */
    bool    discard;    /* ignore the rest */
} s_line;

static void clear_line(void)
{
    s_line.len = 0;
    s_line.plus = 0;
    s_line.escaped = false;
    s_line.partial = false;
    s_line.discard = false;
}

static void add(uint8_t c, bool literal)
{
    if (s_line.discard) {
        return;
    }
    if (s_line.len == LINE_SIZE) {
        /* Only when more follows, so that the last part is never empty and can carry EOI */
        if (s_line.plus == 2) {
            error("line too long");
            s_line.discard = true;
            return;
        }
        if (!send(s_line.data, s_line.len, false)) {
            s_line.discard = true;
            return;
        }
        s_line.partial = true;
        s_line.len = 0;
        s_line.plus = 0;
    }
    if (c == '+' && !literal && !s_line.partial && s_line.plus < 2 && s_line.plus == s_line.len) {
        s_line.plus++;
    }
    s_line.data[s_line.len++] = c;
}

/* Last part of a line */
static void send_line(void)
{
    static const char *const eos[] = { "\r\n", "\r", "\n", "" };

    for (const char *p = eos[s_cfg.eos]; *p; p++) {
        s_line.data[s_line.len++] = *p;
    }
    if (!s_cfg.automatic) {
        send(s_line.data, s_line.len, s_cfg.eoi);
    } else if (wait_lock(&s_device, true, bus_deadline())) {
        /* Nobody else gets the answer */
        if (send(s_line.data, s_line.len, s_cfg.eoi)) {
            receive(-1);
        }
        gpib_lock_release(&s_device);
    }
}

static void end_line(void)
{
    if (s_line.len > 0 && !s_line.discard) {
        if (s_line.plus == 2) {
            s_line.data[s_line.len] = '\0';
            command((char *)s_line.data + 2);
            memset(s_line.data, 0, s_line.len);     /* may be a password */
        } else {
            send_line();
        }
    }
    clear_line();
}

/* True if what is typed next must not be readable */
static bool is_secret(void)
{
    if (s_line.plus != 2) {
        return false;
    }
    s_line.data[s_line.len] = '\0';
    for (size_t i = 0; i < atomic_load(&s_n_added); i++) {
        const terminal_command_t *a = s_added[i];
        char *args = match((char *)s_line.data + 2, a->name);
        size_t n = a->secret ? strlen(a->secret) : 0;

        if (args && n > 0 && strncmp(args, a->secret, n) == 0 && args[n] == ' ') {
            return true;
        }
    }
    return false;
}

static void echo(uint8_t c)
{
    if (c == '\r' || c == '\n') {
        port_write("\r\n", 2, HOST_TIMEOUT_MS);
    } else if (c >= ' ' && c != 0x7F) {
        port_write(is_secret() ? (const uint8_t *)"*" : &c, 1, HOST_TIMEOUT_MS);
    }
}

static void terminal(void *arg)
{
    for (;;) {
        uint8_t c = next_byte();

        if (s_cfg.verbose) {
            echo(c);
        }
        if (s_line.escaped) {
            s_line.escaped = false;
            add(c, true);
        } else if (c == ESC) {
            s_line.escaped = true;
        } else if (c == '\r' || c == '\n') {
            end_line();
        } else if (s_cfg.verbose && c == CTRL_C) {
            echo('\n');
            clear_line();
        } else if (s_cfg.verbose && (c == '\b' || c == 0x7F)) {
            if (s_line.len > 0) {
                s_line.len--;
                s_line.plus = s_line.plus < s_line.len ? s_line.plus : s_line.len;
                port_write("\b \b", 3, HOST_TIMEOUT_MS);
            }
        } else {
            add(c, false);
        }
    }
}

esp_err_t terminal_start(void)
{
    static StaticTask_t task_buf;
    static StackType_t stack[STACK_SIZE];
    esp_err_t err = port_init();

    if (err != ESP_OK) {
        return err;
    }
    esp_log_set_vprintf(log_output);
    gpib_lock_add(&s_device);
    gpib_lock_add(&s_bus);
    xTaskCreateStaticPinnedToCore(terminal, "terminal", STACK_SIZE, NULL, TASK_PRIO,
                                  stack, &task_buf, TASK_CORE);
    return ESP_OK;
}

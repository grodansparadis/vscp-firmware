#define _POSIX_C_SOURCE 200809L
#include "backends.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static bool monotonic_ms(uint64_t *value)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        return false;
    }
    *value = (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
    return true;
}

static bool wait_for_tool(pid_t child, uint32_t timeout_ms)
{
    uint64_t start, now;
    if (monotonic_ms(&start)) {
        for (;;) {
            int status;
            const pid_t result = waitpid(child, &status, WNOHANG);
            if (result == child) {
                return WIFEXITED(status) && WEXITSTATUS(status) == 0;
            }
            if (result < 0 && errno != EINTR) {
                return false;
            }
            if (!monotonic_ms(&now) || now - start >= timeout_ms) {
                break;
            }
            const struct timespec pause = {.tv_nsec = 20 * 1000 * 1000};
            nanosleep(&pause, NULL);
        }
    }

    /* The subprocess owns a separate group, including tool subprocesses. */
    kill(-child, SIGKILL);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
    }
    return false;
}

static bool run(const vscp_tool_config_t *config, char *const args[])
{
    posix_spawnattr_t attributes;
    if (posix_spawnattr_init(&attributes) != 0) {
        return false;
    }
    pid_t child;
    const bool spawned = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP) == 0 &&
                         posix_spawnattr_setpgroup(&attributes, 0) == 0 &&
                         posix_spawn(&child, config->executable, NULL, &attributes,
                                     args, environ) == 0;
    posix_spawnattr_destroy(&attributes);
    return spawned && wait_for_tool(child, config->timeout_ms);
}

static bool compare_file(const char *path, const uint8_t *image, size_t size)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        return false;
    }
    bool ok = true;
    while (size && ok) {
        uint8_t data[512];
        const size_t count = size < sizeof data ? size : sizeof data;
        ok = fread(data, 1, count, file) == count && memcmp(data, image, count) == 0;
        image += count;
        size -= count;
    }
    ok = ok && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    return ok;
}

static bool program(const vscp_tool_config_t *cfg, char *firmware, char *readback,
                    const uint8_t *image, size_t size)
{
    char *tool = (char *)cfg->executable;
    char *port = (char *)cfg->port;
    switch (cfg->target) {
    case VSCP_LPC55S69: {
        char count[24];
        snprintf(count, sizeof count, "%zu", size);
        char *erase[] = {tool, "-p", port, "flash-erase-region", "0", count, NULL};
        char *write[] = {tool, "-p", port, "write-memory", "0", firmware, NULL};
        char *read[] = {tool, "-p", port, "read-memory", "0", count, readback, NULL};
        return run(cfg, erase) && run(cfg, write) && run(cfg, read) &&
               compare_file(readback, image, size);
    }
    case VSCP_ARDUINO_DUE: {
        char option[256];
        if (snprintf(option, sizeof option, "--port=%s", port) >= (int)sizeof option) {
            return false;
        }
        char *args[] = {tool, option, "-U", "false", "-e", "-w", "-v",
                        "-b", firmware, "-R", NULL};
        return run(cfg, args);
    }
    case VSCP_RENESAS_RA_UART: {
        char *args[] = {tool, "-d", "RA", "-port", port, "-if", "uart",
                        "-file", firmware, "-a", NULL};
        return run(cfg, args);
    }
    case VSCP_CH32V307: {
        char *identify[] = {tool, "--serial", "--port", port, "info", "--chip", "CH32V307", NULL};
        char *args[] = {tool, "--serial", "--port", port, "flash", "--no-reset", firmware, NULL};
        return run(cfg, identify) && run(cfg, args);
    }
    }
    return false;
}

static bool write_hex(FILE *file, const uint8_t *image, size_t size)
{
    for (size_t offset = 0; offset < size;) {
        if ((offset & 0xffffu) == 0) {
            const unsigned upper = (unsigned)(offset >> 16);
            const unsigned check = (0u - (6u + (upper >> 8) + (upper & 255u))) & 255u;
            if (fprintf(file, ":02000004%04X%02X\n", upper, check) < 0) {
                return false;
            }
        }
        const unsigned address = (unsigned)(offset & 0xffffu);
        const unsigned count = size - offset < 16 ? (unsigned)(size - offset) : 16u;
        unsigned check = count + (address >> 8) + (address & 255u);
        if (fprintf(file, ":%02X%04X00", count, address) < 0) {
            return false;
        }
        for (unsigned i = 0; i < count; ++i) {
            const unsigned value = image[offset + i];
            check += value;
            if (fprintf(file, "%02X", value) < 0) {
                return false;
            }
        }
        if (fprintf(file, "%02X\n", (0u - check) & 255u) < 0) {
            return false;
        }
        offset += count;
    }
    return fputs(":00000001FF\n", file) >= 0;
}

bool vscp_program_with_tool(void *context, const uint8_t *image, size_t size)
{
    const vscp_tool_config_t *cfg = context;
    if (!cfg || !cfg->executable || cfg->executable[0] != '/' || !cfg->port ||
        strncmp(cfg->port, "/dev/", 5) != 0 || !cfg->timeout_ms || !cfg->enter ||
        !image || !size || size > cfg->max_image_size ||
        cfg->target < VSCP_LPC55S69 || cfg->target > VSCP_CH32V307 ||
        (cfg->target != VSCP_ARDUINO_DUE && !cfg->restart) ||
        (cfg->target == VSCP_LPC55S69 && (size % 512u || size > 0x90000u)) ||
        (cfg->target == VSCP_ARDUINO_DUE && size > 512u * 1024u) ||
        (cfg->target == VSCP_CH32V307 && size > 256u * 1024u) ||
        (cfg->target == VSCP_RENESAS_RA_UART && size > 2u * 1024u * 1024u)) {
        return false;
    }

    char directory[] = "/tmp/vscp-program-XXXXXX";
    if (!mkdtemp(directory)) {
        return false;
    }
    char firmware[sizeof directory + sizeof "/firmware.hex"];
    char readback[sizeof directory + sizeof "/readback.bin"];
    snprintf(firmware, sizeof firmware, "%s/firmware.%s", directory,
             cfg->target == VSCP_RENESAS_RA_UART ? "hex" : "bin");
    snprintf(readback, sizeof readback, "%s/readback.bin", directory);
    const int fd = open(firmware, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    bool ok = false;
    if (fd >= 0) {
        FILE *file = fdopen(fd, "wb");
        if (file) {
            const bool written = cfg->target == VSCP_RENESAS_RA_UART
                ? write_hex(file, image, size)
                : fwrite(image, 1, size, file) == size;
            ok = fclose(file) == 0 && written;
        } else {
            close(fd);
        }
    }
    ok = ok && cfg->enter(cfg->board) && program(cfg, firmware, readback, image, size);
    if (ok && cfg->target != VSCP_ARDUINO_DUE) {
        ok = cfg->restart(cfg->board);
    }
    unlink(readback);
    unlink(firmware);
    rmdir(directory);
    return ok;
}

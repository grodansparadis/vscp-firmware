#define _POSIX_C_SOURCE 200809L
#include "picotool_posix.h"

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

static bool wait_for_update(pid_t child, uint32_t timeout_ms)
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

    /* Terminate the entire subprocess group on timeout. */
    kill(-child, SIGKILL);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
    }
    return false;
}

static bool run_picotool(const vscp_picotool_config_t *config, char *filename,
                         unsigned bus, unsigned address)
{
    char bus_text[4], address_text[4];
    snprintf(bus_text, sizeof bus_text, "%u", bus);
    snprintf(address_text, sizeof address_text, "%u", address);
    char *args[] = {
        (char *)config->executable, "load", "--verify", "--execute", filename,
        "--bus", bus_text, "--address", address_text, "--vid", "11914",
        "--pid", config->chip == VSCP_PICO_RP2040 ? "3" : "15", NULL
    };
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
    return spawned && wait_for_update(child, config->timeout_ms);
}

static uint32_t read_le32(const uint8_t *bytes)
{
    return bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) |
           ((uint32_t)bytes[3] << 24);
}

static bool uf2_matches_chip(const uint8_t *uf2, size_t size, vscp_pico_chip_t chip)
{
    if (!uf2 || !size || size % 512u) {
        return false;
    }
    bool has_application_family = false;
    for (size_t offset = 0; offset < size; offset += 512u) {
        const uint8_t *block = uf2 + offset;
        if (read_le32(block) != UINT32_C(0x0a324655) ||
            read_le32(block + 4) != UINT32_C(0x9e5d5157) ||
            read_le32(block + 508) != UINT32_C(0x0ab16f30) ||
            read_le32(block + 16) > 476) {
            return false;
        }
        if (read_le32(block + 8) & UINT32_C(0x2000)) {
            const uint32_t family = read_le32(block + 28);
            if (family == UINT32_C(0xe48bff56)) {
                if (chip != VSCP_PICO_RP2040) {
                    return false;
                }
                has_application_family = true;
            }
            if (family == UINT32_C(0xe48bff59) || family == UINT32_C(0xe48bff5a) ||
                family == UINT32_C(0xe48bff5b)) {
                if (chip != VSCP_PICO_RP2350) {
                    return false;
                }
                has_application_family = true;
            }
        }
    }
    return has_application_family;
}

bool vscp_picotool_load(void *context, const uint8_t *uf2, size_t size)
{
    const vscp_picotool_config_t *config = context;
    if (!config || !config->executable || config->executable[0] != '/' ||
        !config->timeout_ms || !config->enter_bootsel ||
        (config->chip != VSCP_PICO_RP2040 && config->chip != VSCP_PICO_RP2350) ||
        !uf2_matches_chip(uf2, size, config->chip)) {
        return false;
    }

    char directory[] = "/tmp/vscp-pico-XXXXXX";
    if (!mkdtemp(directory)) {
        return false;
    }
    char filename[sizeof directory + sizeof "/update.uf2"];
    snprintf(filename, sizeof filename, "%s/update.uf2", directory);
    const int fd = open(filename, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    bool ok = false;
    if (fd >= 0) {
        FILE *file = fdopen(fd, "wb");
        if (file) {
            const bool written = fwrite(uf2, 1, size, file) == size;
            ok = fclose(file) == 0 && written;
        } else {
            close(fd);
        }
    }
    unsigned bus = 0, address = 0;
    ok = ok && config->enter_bootsel(config->entry_context, &bus, &address) &&
         bus > 0 && bus <= 255 && address > 0 && address <= 127 &&
         run_picotool(config, filename, bus, address);
    unlink(filename);
    rmdir(directory);
    return ok;
}

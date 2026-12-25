#define _POSIX_C_SOURCE 200809L
#include "nrfutil_posix.h"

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

static bool wait_for_dfu(pid_t child, uint32_t timeout_ms)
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

    /* The subprocess owns a separate group, including nrfutil plugins. */
    kill(-child, SIGKILL);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
    }
    return false;
}

static bool run_nrfutil(const vscp_nrfutil_config_t *config, char *filename)
{
    char baud[16];
    snprintf(baud, sizeof baud, "%lu", (unsigned long)config->baud_rate);
    char *args[] = {
        (char *)config->executable, "nrf5sdk-tools", "dfu", "serial",
        "--package", filename, "--port", (char *)config->port, "--baud-rate", baud, NULL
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
    return spawned && wait_for_dfu(child, config->timeout_ms);
}

bool vscp_nrfutil_serial_dfu(void *context, const uint8_t *package, size_t size)
{
    const vscp_nrfutil_config_t *config = context;
    if (!config || !config->executable || config->executable[0] != '/' ||
        !config->port || !config->port[0] || !config->baud_rate || !config->timeout_ms ||
        !config->enter_dfu || !package || size < 4 || memcmp(package, "PK\x03\x04", 4) != 0) {
        return false;
    }

    char directory[] = "/tmp/vscp-nrf52-dfu-XXXXXX";
    if (!mkdtemp(directory)) {
        return false;
    }
    char filename[sizeof directory + sizeof "/update.zip"];
    snprintf(filename, sizeof filename, "%s/update.zip", directory);
    const int fd = open(filename, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    bool ok = false;
    if (fd >= 0) {
        FILE *file = fdopen(fd, "wb");
        if (file) {
            const bool written = fwrite(package, 1, size, file) == size;
            ok = fclose(file) == 0 && written;
        } else {
            close(fd);
        }
    }
    ok = ok && config->enter_dfu(config->entry_context) && run_nrfutil(config, filename);
    unlink(filename);
    rmdir(directory);
    return ok;
}

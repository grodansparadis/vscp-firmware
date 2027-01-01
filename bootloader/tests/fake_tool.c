/*
  A fake programming tool for the backend tests. See fake_tool.h.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#define _POSIX_C_SOURCE 200809L

#include "fake_tool.h"
#include "harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char tool_dir[256];
char tool_path[300];

void
make_fake_tool(void)
{
  const char *tmp = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
  snprintf(tool_dir, sizeof tool_dir, "%s/vscp-boot-test-XXXXXX", tmp);
  CHECK(mkdtemp(tool_dir) != NULL);
  snprintf(tool_path, sizeof tool_path, "%s/tool", tool_dir);
  FILE *f = fopen(tool_path, "w");
  CHECK(f != NULL);
  if (!f) {
    return;
  }
  fputs("#!/bin/sh\n"
        "printf '%s\\n' \"$*\" >> \"$FAKE_TOOL_DIR/log\"\n"
        "if [ -n \"$FAKE_TOOL_SLEEP\" ]; then sleep \"$FAKE_TOOL_SLEEP\"; fi\n"
        "case \"$*\" in *\"$FAKE_TOOL_FAIL\"*) [ -n \"$FAKE_TOOL_FAIL\" ] && exit 3;; esac\n"
        "for a in \"$@\"; do case \"$a\" in */firmware.*|*/update.*) cp \"$a\" \"$FAKE_TOOL_DIR/firmware\";; esac; done\n"
        "case \"$*\" in *read-memory*) for a in \"$@\"; do last=\"$a\"; done; "
        "cp \"$FAKE_TOOL_DIR/firmware\" \"$last\";; esac\n"
        "exit 0\n",
        f);
  fclose(f);
  chmod(tool_path, 0700);
  setenv("FAKE_TOOL_DIR", tool_dir, 1);
}

char *
read_tool_file(const char *name, size_t *size)
{
  char path[400];
  snprintf(path, sizeof path, "%s/%s", tool_dir, name);
  FILE *f = fopen(path, "rb");
  *size   = 0;
  if (!f) {
    return NULL;
  }
  char *buf = (char *) malloc(1 << 20);
  *size     = fread(buf, 1, (1 << 20) - 1, f);
  buf[*size] = 0;
  fclose(f);
  return buf;
}

void
clear_tool_state(void)
{
  char path[400];
  snprintf(path, sizeof path, "%s/log", tool_dir);
  unlink(path);
  snprintf(path, sizeof path, "%s/firmware", tool_dir);
  unlink(path);
  unsetenv("FAKE_TOOL_SLEEP");
  unsetenv("FAKE_TOOL_FAIL");
}

void
remove_fake_tool(void)
{
  clear_tool_state();
  unlink(tool_path);
  rmdir(tool_dir);
}

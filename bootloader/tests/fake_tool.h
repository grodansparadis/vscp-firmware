/*
  A fake programming tool for the backend tests: a shell script that logs
  its arguments, keeps a copy of the firmware file it was given and
  answers read-memory from it. Environment: FAKE_TOOL_SLEEP (seconds to
  hang), FAKE_TOOL_FAIL (exit 3 when the arguments contain this text).

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef VSCP_BOOT_FAKE_TOOL_H
#define VSCP_BOOT_FAKE_TOOL_H

#include <stddef.h>

extern char tool_path[300];

void make_fake_tool(void);
/* Contents of "log" or "firmware" in the tool directory (free() it), or NULL */
char *read_tool_file(const char *name, size_t *size);
void clear_tool_state(void);
void remove_fake_tool(void);

#endif

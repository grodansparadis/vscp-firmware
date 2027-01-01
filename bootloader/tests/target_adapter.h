/*
  Adapters from the generic test target to one loader's C API.

  TARGET_ADAPTER(vscp_gateway) defines rx(), poll_fn() and send_fn() for
  the functions vscp_gateway_boot_receive() and so on, and checks that the
  loader's event type has the layout of ev_t.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef VSCP_BOOT_TARGET_ADAPTER_H
#define VSCP_BOOT_TARGET_ADAPTER_H

#include "harness.h"

#include <stddef.h>

#define TARGET_ADAPTER(P)                                                                                              \
  _Static_assert(sizeof(P##_event_t) == sizeof(ev_t), "event layout");                                                 \
  _Static_assert(offsetof(P##_event_t, data) == offsetof(ev_t, data), "event layout");                                 \
  _Static_assert(offsetof(P##_event_t, sender) == offsetof(ev_t, sender), "event layout");                             \
  static int rx(void *b, const ev_t *ev, uint16_t page, bool allow, uint64_t now)                                      \
  {                                                                                                                    \
    return (int) P##_boot_receive((P##_boot_t *) b, (const P##_event_t *) (const void *) ev, page, allow, now);        \
  }                                                                                                                    \
  static void poll_fn(void *b, uint64_t now)                                                                           \
  {                                                                                                                    \
    P##_boot_poll((P##_boot_t *) b, now);                                                                              \
  }                                                                                                                    \
  static void send_fn(void *ctx, const P##_event_t *ev)                                                                \
  {                                                                                                                    \
    harness_send(ctx, ev);                                                                                             \
  }

#endif

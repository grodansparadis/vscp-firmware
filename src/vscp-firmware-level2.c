/* ******************************************************************************
 * 	VSCP (Very Simple Control Protocol)
 * 	https://www.vscp.org
 *
 * The MIT License (MIT)
 *
 * Copyright (c) 2000-2026 Ake Hedman, the VSCP Project <info@grodansparadis.com>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * This file is part of VSCP - Very Simple Control Protocol
 * https://www.vscp.org
 *
 * ******************************************************************************
 */

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <vscp-class.h>
#include <vscp-firmware-helper.h>
#include <vscp-type.h>
#include <vscp.h>

#include "vscp-firmware-level2.h"

#include "vscp-compiler.h"
#include "vscp-projdefs.h"

#define unused(x) ((void) x)

/* Constants */

/* Globals */

// ---------------------------------------------------------------------------
// Safe memory copy: copies min(src_size, dst_size) bytes to ensure the
// destination can always hold the source data (CWE-120 mitigation).
// ---------------------------------------------------------------------------
static size_t
vscp_frmw2_memcpy(void *dst, size_t dst_size, const void *src, size_t src_size)
{
  size_t n         = (src_size < dst_size) ? src_size : dst_size;
  uint8_t *d       = (uint8_t *) dst;
  const uint8_t *s = (const uint8_t *) src;
  for (size_t i = 0; i < n; i++) {
    d[i] = s[i];
  }
  return n;
}

// ---------------------------------------------------------------------------
// Validate that pctx and all mandatory ops callbacks are non-NULL.
// Mandatory: get_milliseconds, get_timestamp, send_event, set_event_time,
//            read_reg, write_reg, stdreg_change
// ---------------------------------------------------------------------------
static inline int
vscp_frmw2_check_ctx(const vscp_frmw2_firmware_context_t *pctx)
{
  if (NULL == pctx || NULL == pctx->ops || NULL == pctx->ops->get_milliseconds || NULL == pctx->ops->get_timestamp ||
      NULL == pctx->ops->send_event || NULL == pctx->ops->set_event_time || NULL == pctx->ops->read_reg ||
      NULL == pctx->ops->write_reg || NULL == pctx->ops->stdreg_change) {
    return VSCP_ERROR_INIT_MISSING;
  }
  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_init
//

int
vscp_frmw2_init(vscp_frmw2_firmware_context_t *const pctx)
{
  int rv;

  if (VSCP_ERROR_SUCCESS != vscp_frmw2_check_ctx(pctx)) {
    return VSCP_ERROR_INIT_MISSING;
  }

  pctx->alarm_status       = 0; // No alarms yet
  pctx->errorCounter       = 0; // No errors yet
  pctx->page_select        = 0;
  pctx->reset_device_flags = 0; // VSCP_TYPE_PROTOCOL_RESET_DEVICE

  if (VSCP_LEVEL1 == pctx->level) {
    /*!
      We do not use the GUID in level I for communication
      instead we use a 8-bit or 16-bit nickname.
    */
    // pctx->guid[14] = (pctx->nickname >> 8) & 0xff;
    // pctx->guid[15] = pctx->nickname & 0xff;

    // We are in limbo still
    pctx->state = FRMW2_STATE_NONE;

    if (VSCP_FRMW2_UNASSIGNED == pctx->probe_timeout) {
      // Set default
      pctx->probe_timeout = VSCP_PROBE_TIMEOUT;
    }

    if (VSCP_FRMW2_UNASSIGNED == pctx->probe_timeout_count) {
      // Set default
      pctx->probe_timeout_count = VSCP_PROBE_TIMEOUT_COUNT;
    }

    if (0xffff == pctx->nickname) {

      pctx->probe_nickname = 0; // First check for a segment controller

      // Get a starttime
      pctx->timer = pctx->ops->get_milliseconds(pctx);

      // Send probe
      vscp_event_t *pevrply = vscp_fwhlp_newEvent();
      if (NULL == pevrply) {
        return VSCP_ERROR_MEMORY;
      }
      if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 2))) {
        vscp_fwhlp_deleteEvent(&pevrply);
        return rv;
      }
      pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
      pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_NEW_NODE_ONLINE;
      if (pctx->bUse16BitNickname) {
        pevrply->sizeData = 2;
        pevrply->pdata[0] = 0; // We probe segment controller
        pevrply->pdata[1] = 0;
      }
      else {
        pevrply->sizeData = 1;
        pevrply->pdata[0] = 0; // We probe segment controller
      }

      // Send new node online
      if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pevrply))) {
        vscp_fwhlp_deleteEvent(&pevrply);
        return rv;
      }

      vscp_fwhlp_deleteEvent(&pevrply);

      // We are now in probe state (waiting for segment controller probe)
      pctx->state    = FRMW2_STATE_PROBE;
      pctx->substate = FRMW2_SUBSTATE_SEGCTRL_PROBE_WAITING;
    }
    else {
      vscp_frmw2_send_probe(pctx, OPT_NEW_NODE_ONLINE);

      // Send heartbeat
      pctx->last_heartbeat = pctx->ops->get_milliseconds(pctx);
      vscp_frmw2_send_heartbeat(pctx);

      // Send caps
      if ((VSCP_LEVEL2 == pctx->level)) {
        pctx->last_caps = pctx->ops->get_milliseconds(pctx);
        vscp_frmw2_send_caps(pctx);
      }

      pctx->state = FRMW2_STATE_ACTIVE;
    }
  }
  else {
    // In level 2 we use the set GUID

    // Send heartbeat
    pctx->last_heartbeat = pctx->ops->get_milliseconds(pctx);
    vscp_frmw2_send_heartbeat(pctx);

    // Send caps
    pctx->last_caps = pctx->ops->get_milliseconds(pctx);
    vscp_frmw2_send_caps(pctx);

    // We go to active right away if level II
    pctx->state = FRMW2_STATE_ACTIVE;
  }

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_send_probe
//

int
vscp_frmw2_send_probe(vscp_frmw2_firmware_context_t *pctx, int bNewNodeOnLine)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  // Send probe
  vscp_event_t *pev = vscp_fwhlp_newEvent();
  if (NULL == pev) {
    return VSCP_ERROR_MEMORY;
  }
  if (VSCP_ERROR_SUCCESS != vscp_frmw2_setup_event(pctx, pev, 2)) {
    vscp_fwhlp_deleteEvent(&pev);
    return VSCP_ERROR_MEMORY;
  }
  pev->vscp_class = VSCP_CLASS1_PROTOCOL;
  pev->vscp_type  = VSCP_TYPE_PROTOCOL_NEW_NODE_ONLINE;

  if (bNewNodeOnLine) {
    pev->sizeData = 0;
  }
  else {
    // A probe carries the nickname being tested, not the node's own
    // (still unassigned) nickname.
    if (pctx->bUse16BitNickname) {
      pev->sizeData = 2;
      pev->pdata[0] = (pctx->probe_nickname >> 8) & 0xff;
      pev->pdata[1] = pctx->probe_nickname & 0xff;
    }
    else {
      pev->sizeData = 1;
      pev->pdata[0] = pctx->probe_nickname & 0xff;
    }
  }

  // Send probe
  int result = pctx->ops->send_event(pctx, pev);
  vscp_fwhlp_deleteEvent(&pev);
  return result;
}

///////////////////////////////////////////////////////////////////////////////
// frmw2_level1_view
//
// Set pctx->vscp_class, pctx->offset and pctx->ifguid for pev. A proxy event
// (CLASS2_LEVEL1_*, class 512-1023) is a Level I event with the GUID of the
// interface in front of its data: its Level I class is class - 512 and its
// Level I data starts at offset 16 (EVDTA/ADJSIZEV). Every function that
// checks the class of a Level I event calls this first, so that it does not
// depend on what an earlier event left in the context, and checks
// pctx->vscp_class, not pev->vscp_class. A proxy event too short for the
// interface GUID keeps its class and is handled as nothing.
//

static void
frmw2_level1_view(vscp_frmw2_firmware_context_t *pctx, const vscp_event_t *const pev)
{
  pctx->vscp_class = 0;
  pctx->offset     = 0;
  memset(pctx->ifguid, 0, sizeof(pctx->ifguid));

  if (NULL == pev) {
    return;
  }

  pctx->vscp_class = pev->vscp_class;

  if ((pev->vscp_class >= 512) && (pev->vscp_class < 1024) && (NULL != pev->pdata) &&
      (pev->sizeData >= sizeof(pctx->ifguid))) {
    memcpy(pctx->ifguid, pev->pdata, sizeof(pctx->ifguid)); // Save interface GUID
    pctx->offset = 16;                                       // Data is at offset 16
    pctx->vscp_class -= 512;                                 // Make it a standard level I event
  }
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_nickname_discovery
//

int
vscp_frmw2_nickname_discovery(vscp_frmw2_firmware_context_t *pctx, const vscp_event_t *const pev)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv = VSCP_ERROR_SUCCESS;

  // If there is an event we should check if we should react
  // on it
  if (NULL != pev) {

    if (pev->sizeData > 0 && NULL == pev->pdata) {
      return VSCP_ERROR_INVALID_POINTER;
    }

    frmw2_level1_view(pctx, pev);

    if ((VSCP_CLASS1_PROTOCOL == pctx->vscp_class) && (VSCP_TYPE_PROTOCOL_PROBE_ACK == pev->vscp_type)) {
      // No check for nickname if we are probing for as egment controller
      if (FRMW2_SUBSTATE_SEGCTRL_PROBE_WAITING != pctx->substate) {
        if (pctx->bUse16BitNickname) {
          // 16-bit nickname
          if (construct_unsigned16(pev->GUID[14], pev->GUID[15]) != pctx->probe_nickname) {
            // not to us
            return VSCP_ERROR_SUCCESS;
          }
        }
        else {
          // 8-bit nickname
          if (pev->GUID[15] != pctx->probe_nickname) {
            // Not to us
            return VSCP_ERROR_SUCCESS;
          }
        }
      }

      // We got a response from a node with the same nickname
      if (FRMW2_STATE_PROBE == pctx->state) {
        if (FRMW2_SUBSTATE_NONE == pctx->substate) {
          ; // We do nothing
        }
        else if (FRMW2_SUBSTATE_SEGCTRL_PROBE_WAITING == pctx->substate) {
          // Segment controller responded
          pctx->state = FRMW2_STATE_PREACTIVE;
          pctx->timer = pctx->ops->get_milliseconds(pctx);
        }
        else if (FRMW2_SUBSTATE_PROBE_WAITING == pctx->substate) {

          // Try next nickname
          pctx->probe_nickname++;

          // reset test time and count
          pctx->probe_timeout_count = 0;
          pctx->timer               = pctx->ops->get_milliseconds(pctx);

          // Check to see if we have tested all nicknames
          // (0xff / 0xffff are reserved for "no nickname")
          if ((pctx->bUse16BitNickname && (pctx->probe_nickname >= 0xffff)) ||
              (!pctx->bUse16BitNickname && (pctx->probe_nickname >= 0xff))) {
            // Nothing more we can do.
            pctx->state = FRMW2_STATE_ERROR;
          }
        }
      }
    }
  }
  else {
    // No event
    if (FRMW2_STATE_PROBE == pctx->state) {
      if (FRMW2_SUBSTATE_NONE == pctx->substate) {
        pctx->probe_timeout_count = 0;
      SEND_PROBE:
        pctx->timer = pctx->ops->get_milliseconds(pctx);

        // Send probe
        if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_send_probe(pctx, OPT_PROBE))) {
          return rv;
        }
        if (pctx->probe_nickname) {
          // Standard probe
          pctx->substate = FRMW2_SUBSTATE_PROBE_WAITING;
        }
        else {
          // If we probe the segment controller (nickname = 0) - Longer timeout
          pctx->substate = FRMW2_SUBSTATE_SEGCTRL_PROBE_WAITING;
        }
      }
      else if (FRMW2_SUBSTATE_SEGCTRL_PROBE_WAITING == pctx->substate) {
        // Timeout
        if ((pctx->ops->get_milliseconds(pctx) - pctx->timer) > VSCP_SEGCTRL_PROBE_TIMEOUT) {
          // revert to normal probe
          pctx->probe_nickname      = 1; // Start with first non segment ctrl node
          pctx->substate            = FRMW2_SUBSTATE_PROBE_WAITING;
          pctx->probe_timeout_count = 0;
          pctx->timer               = pctx->ops->get_milliseconds(pctx);
          goto SEND_PROBE;
        }
      }
      else if (FRMW2_SUBSTATE_PROBE_WAITING == pctx->substate) {
        // Timeout
        if ((pctx->ops->get_milliseconds(pctx) - pctx->timer) > VSCP_PROBE_TIMEOUT) {
          // If we have probed three times we are done
          if (pctx->probe_timeout_count >= VSCP_PROBE_TIMEOUT_COUNT) {

            // We use this nickname
            pctx->nickname = pctx->probe_nickname;

            // Inform app. that nickname changed so it can be persisted
            // (as is done when a segment controller sets it)
            pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_NICKNAME_ID_MSB);
            pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_NICKNAME_ID_LSB);

            pctx->state    = FRMW2_STATE_ACTIVE;
            pctx->substate = FRMW2_SUBSTATE_NONE;
            // Set id
            // pctx->guid[15] = pctx->nickname & 0xff;
            // pctx->guid[14] = (pctx->nickname >> 8) & 0xff;
            return vscp_frmw2_send_probe(pctx, OPT_NEW_NODE_ONLINE);
          }
          else {
            pctx->probe_timeout_count++;
            pctx->timer = pctx->ops->get_milliseconds(pctx);
            goto SEND_PROBE;
          }
        }
      }
    }
  }

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_nickname_wait
//

int
vscp_frmw2_nickname_wait(vscp_frmw2_firmware_context_t *pctx, const vscp_event_t *const pev)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  /* NOTE: Each event allocated within this function (evrply/evrply2) is freed within its own block before return. */
  int rv = VSCP_ERROR_SUCCESS;

  // If segment controller does not respond withing set timeout period
  // go back to probe state
  if ((pctx->ops->get_milliseconds(pctx) - pctx->timer) > VSCP_SEGCTRL_RESPONSE_TIMEOUT) {
    // No nickname from the segment controller: probe for a free nickname,
    // starting with 1 (the segment controller is not probed again)
    pctx->probe_nickname      = 1;
    pctx->probe_timeout_count = 0;
    pctx->state               = FRMW2_STATE_PROBE;
    pctx->substate            = FRMW2_SUBSTATE_NONE;
    return vscp_frmw2_nickname_discovery(pctx, NULL);
  }

  // If no event to handle noting more to do for now
  if (NULL == pev) {
    return VSCP_ERROR_SUCCESS;
  }

  if (pev->sizeData > 0 && NULL == pev->pdata) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  frmw2_level1_view(pctx, pev);

  if (VSCP_CLASS1_PROTOCOL == pctx->vscp_class) {

    if (VSCP_TYPE_PROTOCOL_SET_NICKNAME == pev->vscp_type) {
      // 8-bit nickname
      if (2 == ADJSIZEV) {
        // Addressed to us?
        // (an unassigned node has nickname 0xff here and 0xffff in the context)
        if (EVDTA(0) == (pctx->nickname & 0xff)) {

          // Set nickname
          pctx->nickname = EVDTA(1);
          pctx->state    = FRMW2_STATE_ACTIVE;
          pctx->substate = FRMW2_SUBSTATE_NONE;

          // Inform app. that nickname changed
          pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_NICKNAME_ID_MSB);
          pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_NICKNAME_ID_LSB);

          vscp_event_t *pevrply = vscp_fwhlp_newEvent();
          if (NULL == pevrply) {
            return VSCP_ERROR_MEMORY;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 0))) {
            vscp_fwhlp_deleteEvent(&pevrply);
            return rv;
          }
          pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_NICKNAME_ACCEPTED;
          rv                  = pctx->ops->send_event(pctx, pevrply);
          vscp_fwhlp_deleteEvent(&pevrply);
        }
      }
      // 16-bit nickname
      else if (4 == ADJSIZEV) {
        // Addressed to us?
        if (construct_unsigned16(EVDTA(0), EVDTA(1)) == pctx->nickname) {

          // Set nickname
          pctx->nickname = construct_unsigned16(EVDTA(2), EVDTA(3));
          pctx->state    = FRMW2_STATE_ACTIVE;
          pctx->substate = FRMW2_SUBSTATE_NONE;

          // Inform app. that nickname changed
          pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_NICKNAME_ID_MSB);
          pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_NICKNAME_ID_LSB);

          vscp_event_t *pevrply = vscp_fwhlp_newEvent();
          if (NULL == pevrply) {
            return VSCP_ERROR_MEMORY;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 0))) {
            vscp_fwhlp_deleteEvent(&pevrply);
            return rv;
          }
          pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_NICKNAME_ACCEPTED;
          rv                  = pctx->ops->send_event(pctx, pevrply);
          vscp_fwhlp_deleteEvent(&pevrply);
        }
      }
      else {
        rv = VSCP_ERROR_INVALID_FRAME;
      }
    }
  }

  return rv;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_work
//

int
vscp_frmw2_work(vscp_frmw2_firmware_context_t *pctx, const vscp_event_t *const pev)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv = VSCP_ERROR_SUCCESS;

  // Check for init button press   TODO

  // A proxy event (class 512-1023) is handled as the Level I event in it
  frmw2_level1_view(pctx, pev);

  switch (pctx->state) {

    // Just go to probe
    case FRMW2_STATE_NONE:
      pctx->state    = FRMW2_STATE_PROBE;
      pctx->substate = FRMW2_SUBSTATE_NONE;
      return vscp_frmw2_nickname_discovery(pctx, NULL);

    // Probe has been sent (waiting for answer)
    case FRMW2_STATE_PROBE:
      return vscp_frmw2_nickname_discovery(pctx, pev);

    // Happens when segment controller take probe. Wait for nickname
    case FRMW2_STATE_PREACTIVE:
      return vscp_frmw2_nickname_wait(pctx, pev);

    // Normal working state
    case FRMW2_STATE_ACTIVE:
      // Don't return here: the heartbeat/caps timers and the decision
      // matrix below must also run when an event is passed in.
      if (NULL != pev) {
        rv = vscp_frmw2_handle_protocol_event(pctx, pev);
      }
      break;

    // No free address or other error.
    case FRMW2_STATE_ERROR:
      break;
  }

  if (pctx->interval_heartbeat &&
      (pctx->ops->get_milliseconds(pctx) - pctx->last_heartbeat) > pctx->interval_heartbeat) {
    // Send heartbeat
    pctx->last_heartbeat = pctx->ops->get_milliseconds(pctx);
    vscp_frmw2_send_heartbeat(pctx);
  }

  if ((VSCP_LEVEL2 == pctx->level) && pctx->interval_caps &&
      (pctx->ops->get_milliseconds(pctx) - pctx->last_caps) > pctx->interval_caps) {
    // Send caps
    pctx->last_caps = pctx->ops->get_milliseconds(pctx);
    vscp_frmw2_send_caps(pctx);
  }

  // Check if the DM is interested in this event
  if (NULL != pev) {
    vscp_frmw2_feed_dm(pctx, pev);
  }

  return rv;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_handle_protocol_event
//

int
vscp_frmw2_handle_protocol_event(vscp_frmw2_firmware_context_t *pctx, const vscp_event_t *const pev)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  /* NOTE: Each switch-case block that allocates event.pdata with calloc is responsible
   *       for freeing it before exiting the case (including early-return error paths). */
  int rv = VSCP_ERROR_SUCCESS;

  if (NULL == pev) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  if (pev->sizeData > 0 && NULL == pev->pdata) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  frmw2_level1_view(pctx, pev);

  if (VSCP_CLASS1_PROTOCOL == pctx->vscp_class) {

    switch (pev->vscp_type) {

      case VSCP_TYPE_PROTOCOL_SEGCTRL_HEARTBEAT:
        // We do nothing
        break;

      case VSCP_TYPE_PROTOCOL_NEW_NODE_ONLINE:
        // 8-bit node id
        if (1 == ADJSIZEV) {
          // If addressed to us? (only one data byte, EVDTA(1) does not exist)
          if (construct_unsigned16(0, EVDTA(0)) == pctx->nickname) {
            // Confirm probe
            vscp_event_t *pevrply = vscp_fwhlp_newEvent();
            if (NULL == pevrply) {
              rv = VSCP_ERROR_MEMORY;
              break;
            }
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 0))) {
              vscp_fwhlp_deleteEvent(&pevrply);
              break;
            }
            pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
            pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_PROBE_ACK;
            rv                  = pctx->ops->send_event(pctx, pevrply);
            vscp_fwhlp_deleteEvent(&pevrply);
          }
        }
        else if (2 == ADJSIZEV) {
          // If addressed to us?
          if (construct_unsigned16(EVDTA(0), EVDTA(1)) == pctx->nickname) {
            // Confirm probe
            vscp_event_t *pevrply = vscp_fwhlp_newEvent();
            if (NULL == pevrply) {
              rv = VSCP_ERROR_MEMORY;
              break;
            }
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 0))) {
              vscp_fwhlp_deleteEvent(&pevrply);
              break;
            }
            pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
            pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_PROBE_ACK;
            rv                  = pctx->ops->send_event(pctx, pevrply);
            vscp_fwhlp_deleteEvent(&pevrply);
          }
        }
        else if (16 == ADJSIZEV) {
          // 16-bit node id
          if (0 == memcmp(pctx->guid, &EVDTA(0), 16)) {
            vscp_event_t *pevrply = vscp_fwhlp_newEvent();
            if (NULL == pevrply) {
              rv = VSCP_ERROR_MEMORY;
              break;
            }
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 0))) {
              vscp_fwhlp_deleteEvent(&pevrply);
              break;
            }
            pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
            pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_PROBE_ACK;
            rv                  = pctx->ops->send_event(pctx, pevrply);
            vscp_fwhlp_deleteEvent(&pevrply);
          }
        }
        else {
          rv = VSCP_ERROR_INVALID_FRAME;
        }
        break;

      case VSCP_TYPE_PROTOCOL_SET_NICKNAME:
        // 8-bit nickname
        if (2 == ADJSIZEV) {
          // Addressed to us?
          if (construct_unsigned16(0, EVDTA(0)) == pctx->nickname) {

            // Set new nickname
            pctx->nickname = EVDTA(1);

            // Inform app. that nickname changed
            pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_NICKNAME_ID_MSB);
            pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_NICKNAME_ID_LSB);

            vscp_event_t *pevrply = vscp_fwhlp_newEvent();
            if (NULL == pevrply) {
              rv = VSCP_ERROR_MEMORY;
              break;
            }
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 0))) {
              vscp_fwhlp_deleteEvent(&pevrply);
              break;
            }
            pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
            pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_NICKNAME_ACCEPTED;
            rv                  = pctx->ops->send_event(pctx, pevrply);
            vscp_fwhlp_deleteEvent(&pevrply);
          }
        }
        // 16-bit nickname
        else if (4 == ADJSIZEV) {
          // Addressed to us?
          if (construct_unsigned16(EVDTA(0), EVDTA(1)) == pctx->nickname) {

            // Set new nickname
            pctx->nickname = construct_unsigned16(EVDTA(2), EVDTA(3));

            // Inform app. that nickname changed
            pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_NICKNAME_ID_MSB);
            pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_NICKNAME_ID_LSB);

            vscp_event_t *pevrply = vscp_fwhlp_newEvent();
            if (NULL == pevrply) {
              rv = VSCP_ERROR_MEMORY;
              break;
            }
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 0))) {
              vscp_fwhlp_deleteEvent(&pevrply);
              break;
            }
            pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
            pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_NICKNAME_ACCEPTED;
            rv                  = pctx->ops->send_event(pctx, pevrply);
            vscp_fwhlp_deleteEvent(&pevrply);
          }
        }
        else {
          rv = VSCP_ERROR_INVALID_FRAME;
        }
        break;

      case VSCP_TYPE_PROTOCOL_DROP_NICKNAME: {

        uint8_t flags = 0x40; // restore defaults as default
        uint32_t tm   = 0;

        // 8-bit nickname
        if ((ADJSIZEV >= 1) && (ADJSIZEV <= 3)) {
          // Addressed to us?
          if (construct_unsigned16(0, EVDTA(0)) == pctx->nickname) {

            // Get flags
            if (ADJSIZEV > 1) {
              flags = EVDTA(1);
            }
            // Get time to start in seconds
            if (ADJSIZEV > 2) {
              tm = EVDTA(2) * 1000;
            }
          }
        }
        // 16-bit nickname
        else if (4 == ADJSIZEV) {
          flags = EVDTA(2);
          tm    = EVDTA(3) * 1000;
        }
        else {
          rv = VSCP_ERROR_INVALID_FRAME;
        }

        // Handle the event
        if (VSCP_ERROR_SUCCESS == rv) {

          // Lock device if bit 7 is set
          if (flags & 0x80) {
            while (1) {
              // Feed watchdog
              if (NULL != pctx->ops->feed_watchdog) {
                pctx->ops->feed_watchdog(pctx);
              }
            }
          }

          // Restore defaults
          if ((flags & 0x40) && (NULL != pctx->ops->restore_defaults)) {
            pctx->ops->restore_defaults(pctx);
          }

          // Start over and find nickname again...
          if (!(flags & 0x20)) {
            pctx->nickname = 0xffff;
          }

          // If we should delay before restart
          if (tm) {
            pctx->timer = pctx->ops->get_milliseconds(pctx);
            while ((pctx->ops->get_milliseconds(pctx) - pctx->timer) < tm) {
              // Feed watchdog
              if (NULL != pctx->ops->feed_watchdog) {
                pctx->ops->feed_watchdog(pctx);
              }
            }
          }
          vscp_frmw2_init(pctx);
        }
      } break;

      case VSCP_TYPE_PROTOCOL_READ_REGISTER: {

        uint8_t val;
        uint8_t reg;

        // 8-bit id
        if (2 == ADJSIZEV) {
          // Addressed to us?
          if (construct_unsigned16(0, EVDTA(0)) == pctx->nickname) {
            reg = EVDTA(1);
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_read_reg(pctx, reg, &val))) {
              ;
            }
          }
          else {
            // Not to us
            return VSCP_ERROR_SUCCESS;
          }
        }
        // 16-bit id
        else if (3 == ADJSIZEV) {
          // Addressed to us?
          if (construct_unsigned16(EVDTA(0), EVDTA(1)) == pctx->nickname) {
            reg = EVDTA(2);
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_read_reg(pctx, reg, &val))) {
              ;
            }
          }
          else {
            // Not to us
            return VSCP_ERROR_SUCCESS;
          }
        }
        else {
          return VSCP_ERROR_INVALID_FRAME;
        }

        // Send response
        if (VSCP_ERROR_SUCCESS == rv) {
          vscp_event_t *pevrply = vscp_fwhlp_newEvent();
          if (NULL == pevrply) {
            rv = VSCP_ERROR_MEMORY;
            break;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 2))) {
            vscp_fwhlp_deleteEvent(&pevrply);
            break;
          }
          pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_RW_RESPONSE;
          pevrply->pdata[0]   = reg;
          pevrply->pdata[1]   = val;
          rv                  = pctx->ops->send_event(pctx, pevrply);
          vscp_fwhlp_deleteEvent(&pevrply);
        }
      } break;

      case VSCP_TYPE_PROTOCOL_WRITE_REGISTER: {

        uint8_t val;
        uint8_t reg;

        // 8-bit id
        if (3 == ADJSIZEV) {
          // Addressed to us?
          if (construct_unsigned16(0, EVDTA(0)) == pctx->nickname) {
            reg = EVDTA(1);
            val = EVDTA(2);
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_write_reg(pctx, reg, val))) {
              ;
            }
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_read_reg(pctx, reg, &val))) {
              ;
            }
          }
          else {
            // Not to us
            return VSCP_ERROR_SUCCESS;
          }
        }
        // 16-bit id
        else if (4 == ADJSIZEV) {
          // Addressed to us?
          if (construct_unsigned16(EVDTA(0), EVDTA(1)) == pctx->nickname) {
            reg = EVDTA(2);
            val = EVDTA(3);
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_write_reg(pctx, reg, val))) {
              ;
            }
            if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_read_reg(pctx, reg, &val))) {
              ;
            }
          }
          else {
            // Not to us
            return VSCP_ERROR_SUCCESS;
          }
        }
        else {
          rv = VSCP_ERROR_INVALID_FRAME;
        }

        // Send response
        if (VSCP_ERROR_SUCCESS == rv) {
          vscp_event_t *pevrply = vscp_fwhlp_newEvent();
          if (NULL == pevrply) {
            rv = VSCP_ERROR_MEMORY;
            break;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 2))) {
            vscp_fwhlp_deleteEvent(&pevrply);
            break;
          }
          pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_RW_RESPONSE;
          pevrply->pdata[0]   = reg;
          pevrply->pdata[1]   = val;
          rv                  = pctx->ops->send_event(pctx, pevrply);
          vscp_fwhlp_deleteEvent(&pevrply);
        }

      } break;

      case VSCP_TYPE_PROTOCOL_RW_RESPONSE:
        // We do nothing
        break;

      case VSCP_TYPE_PROTOCOL_ENTER_BOOT_LOADER: {

        if ((8 == ADJSIZEV) && (EVDTA(0) == (pctx->nickname & 0xff)) && (EVDTA(1) == pctx->bootloader_algorithm) &&
            (EVDTA(2) == pctx->guid[0]) && (EVDTA(3) == pctx->guid[3]) && (EVDTA(4) == pctx->guid[5]) &&
            (EVDTA(5) == pctx->guid[7]) && (EVDTA(6) == ((pctx->page_select >> 8) & 0xff)) &&
            (EVDTA(7) == ((pctx->page_select) & 0xff)) && (NULL != pctx->ops->enter_bootloader)) {

          // Positive response is sent by bootloader

          pctx->ops->enter_bootloader(pctx);
        }
        else {
          // Send negative response
          vscp_event_t *pevrply = vscp_fwhlp_newEvent();
          if (NULL == pevrply) {
            rv = VSCP_ERROR_MEMORY;
            break;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 0))) {
            vscp_fwhlp_deleteEvent(&pevrply);
            break;
          }
          pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_NACK_BOOT_LOADER;
          rv                  = pctx->ops->send_event(pctx, pevrply);
          vscp_fwhlp_deleteEvent(&pevrply);
        }
      } break;

      case VSCP_TYPE_PROTOCOL_RESET_DEVICE: {
        if (5 == ADJSIZEV) {

          switch (EVDTA(0)) {
            case 0:
              if ((EVDTA(1) == pctx->guid[15]) && (EVDTA(2) == pctx->guid[14]) && (EVDTA(3) == pctx->guid[13]) &&
                  (EVDTA(4) == pctx->guid[12])) {
                pctx->reset_device_flags |= 0x01;
                // One second to receive the rest of the events
                pctx->timer = pctx->ops->get_milliseconds(pctx);
              }
              break;

            case 1:
              if ((EVDTA(1) == pctx->guid[11]) && (EVDTA(2) == pctx->guid[10]) && (EVDTA(3) == pctx->guid[9]) &&
                  (EVDTA(4) == pctx->guid[8])) {
                pctx->reset_device_flags |= 0x02;
              }
              break;

            case 2:
              if ((EVDTA(1) == pctx->guid[7]) && (EVDTA(2) == pctx->guid[6]) && (EVDTA(3) == pctx->guid[5]) &&
                  (EVDTA(4) == pctx->guid[4])) {
                pctx->reset_device_flags |= 0x04;
              }
              break;

            case 3:
              if ((EVDTA(1) == pctx->guid[3]) && (EVDTA(2) == pctx->guid[2]) && (EVDTA(3) == pctx->guid[1]) &&
                  (EVDTA(4) == pctx->guid[0])) {
                pctx->reset_device_flags |= 0x08;
              }
              break;

            default:
              pctx->reset_device_flags = 0;
              break;
          }

          if (0x0f == pctx->reset_device_flags) {
            pctx->reset_device_flags = 0;
            if (NULL != pctx->ops->restore_defaults) {
              pctx->ops->restore_defaults(pctx);
            }
            vscp_frmw2_init(pctx);
            // pctx->ops->reset(pctx);
          }
          else {
            // all events must be received within the specified time
            if ((pctx->ops->get_milliseconds(pctx) - pctx->timer) > VSCP_GUID_RESET_TIMEOUT) {
              // Timeout Start over
              pctx->reset_device_flags = 0;
            }
          }
        }
      } break;

      case VSCP_TYPE_PROTOCOL_PAGE_READ:
        if ((3 == ADJSIZEV) && (pctx->nickname == EVDTA(0))) {
          vscp_frmw2_page_read(pctx, EVDTA(1), EVDTA(2)); // index, count
        }
        else if ((4 == ADJSIZEV) && (pctx->nickname == construct_unsigned16(EVDTA(0), EVDTA(1)))) {
          vscp_frmw2_page_read(pctx, EVDTA(3), EVDTA(3)); // index, count
        }
        break;

      case VSCP_TYPE_PROTOCOL_PAGE_WRITE:
        // Don't handle 16-bit node-id
        if ((ADJSIZEV > 3) && (pctx->nickname == EVDTA(0))) {
          vscp_frmw2_page_write(pctx, EVDTA(1), ADJSIZEV - 2, &EVDTA(2)); // index, count, data
        }
        break;

      case VSCP_TYPE_PROTOCOL_RW_PAGE_RESPONSE:
        // We do nothing
        break;

      case VSCP_TYPE_PROTOCOL_HIGH_END_SERVER_PROBE:
        if (pctx->bHighEndServerResponse) {
          vscp_event_t *pevrply = vscp_fwhlp_newEvent();
          if (NULL == pevrply) {
            rv = VSCP_ERROR_MEMORY;
            break;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 8))) {
            vscp_fwhlp_deleteEvent(&pevrply);
            break;
          }
          pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_HIGH_END_SERVER_RESPONSE;
          pevrply->pdata[0]   = (pctx->high_end_srv_caps >> 8) & 0xff;
          pevrply->pdata[1]   = pctx->high_end_srv_caps & 0xff;
          pevrply->pdata[2]   = (pctx->high_end_ip_address >> 24) & 0xff;
          pevrply->pdata[3]   = (pctx->high_end_ip_address >> 16) & 0xff;
          pevrply->pdata[4]   = (pctx->high_end_ip_address >> 8) & 0xff;
          pevrply->pdata[5]   = pctx->high_end_ip_address & 0xff;
          pevrply->pdata[6]   = (pctx->high_end_srv_port >> 8) & 0xff;
          pevrply->pdata[7]   = pctx->high_end_srv_port & 0xff;
          rv                  = pctx->ops->send_event(pctx, pevrply);
          vscp_fwhlp_deleteEvent(&pevrply);
        }
        break;

      case VSCP_TYPE_PROTOCOL_HIGH_END_SERVER_RESPONSE:
        // We do nothing
        break;

      case VSCP_TYPE_PROTOCOL_INCREMENT_REGISTER: {

        uint8_t val;

        if ((2 == ADJSIZEV) && (pctx->nickname == EVDTA(0))) {

          vscp_frmw2_read_reg(pctx, EVDTA(1), &val);
          val++;
          vscp_frmw2_write_reg(pctx, EVDTA(1), val);

          // Send confirmation
          vscp_event_t *pevrply = vscp_fwhlp_newEvent();
          if (NULL == pevrply) {
            rv = VSCP_ERROR_MEMORY;
            break;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 2))) {
            vscp_fwhlp_deleteEvent(&pevrply);
            break;
          }
          pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_RW_RESPONSE;
          pevrply->pdata[0]   = EVDTA(1);
          pevrply->pdata[1]   = val;
          rv                  = pctx->ops->send_event(pctx, pevrply);
          vscp_fwhlp_deleteEvent(&pevrply);
        }
        else if ((3 == ADJSIZEV) && (pctx->nickname == construct_unsigned16(EVDTA(0), EVDTA(1)))) {

          vscp_frmw2_read_reg(pctx, EVDTA(2), &val);
          val++;
          vscp_frmw2_write_reg(pctx, EVDTA(2), val);

          // Send confirmation
          vscp_event_t *pevrply2 = vscp_fwhlp_newEvent();
          if (NULL == pevrply2) {
            rv = VSCP_ERROR_MEMORY;
            break;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply2, 2))) {
            vscp_fwhlp_deleteEvent(&pevrply2);
            break;
          }
          pevrply2->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply2->vscp_type  = VSCP_TYPE_PROTOCOL_RW_RESPONSE;
          pevrply2->pdata[0]   = EVDTA(1);
          pevrply2->pdata[1]   = val;
          rv                   = pctx->ops->send_event(pctx, pevrply2);
          vscp_fwhlp_deleteEvent(&pevrply2);
        }
      } break;

      case VSCP_TYPE_PROTOCOL_DECREMENT_REGISTER: {

        uint8_t val;

        if ((2 == ADJSIZEV) && (pctx->nickname == EVDTA(0))) {

          vscp_frmw2_read_reg(pctx, EVDTA(1), &val);
          val--;
          vscp_frmw2_write_reg(pctx, EVDTA(1), val);

          // Send confirmation
          vscp_event_t *pevrply = vscp_fwhlp_newEvent();
          if (NULL == pevrply) {
            rv = VSCP_ERROR_MEMORY;
            break;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 2))) {
            vscp_fwhlp_deleteEvent(&pevrply);
            break;
          }
          pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_RW_RESPONSE;
          pevrply->pdata[0]   = EVDTA(1);
          pevrply->pdata[1]   = val;
          rv                  = pctx->ops->send_event(pctx, pevrply);
          vscp_fwhlp_deleteEvent(&pevrply);
        }
        else if ((3 == ADJSIZEV) && (pctx->nickname == construct_unsigned16(EVDTA(0), EVDTA(1)))) {

          vscp_frmw2_read_reg(pctx, EVDTA(2), &val);
          val--;
          vscp_frmw2_write_reg(pctx, EVDTA(2), val);

          // Send confirmation
          vscp_event_t *pevrply2 = vscp_fwhlp_newEvent();
          if (NULL == pevrply2) {
            rv = VSCP_ERROR_MEMORY;
            break;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply2, 2))) {
            vscp_fwhlp_deleteEvent(&pevrply2);
            break;
          }
          pevrply2->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply2->vscp_type  = VSCP_TYPE_PROTOCOL_RW_RESPONSE;
          pevrply2->pdata[0]   = EVDTA(1);
          pevrply2->pdata[1]   = val;
          rv                   = pctx->ops->send_event(pctx, pevrply2);
          vscp_fwhlp_deleteEvent(&pevrply2);
        }
      } break;

      case VSCP_TYPE_PROTOCOL_WHO_IS_THERE:
        if (0 == ADJSIZEV) {
          vscp_frmw2_whois_response(pctx);
        }
        else if ((1 == ADJSIZEV) && ((0xff == EVDTA(0)) || (pctx->nickname == EVDTA(0)))) {
          return vscp_frmw2_whois_response(pctx);
        }
        else if ((2 == ADJSIZEV) && ((0xffff == construct_unsigned16(EVDTA(0), EVDTA(1))) ||
                                     (pctx->nickname == construct_unsigned16(EVDTA(0), EVDTA(1))))) {
          return vscp_frmw2_whois_response(pctx);
        }
        break;

      case VSCP_TYPE_PROTOCOL_WHO_IS_THERE_RESPONSE:
        // We do nothing
        break;

      case VSCP_TYPE_PROTOCOL_GET_MATRIX_INFO:
        rv = vscp_frmw2_report_dmatrix(pctx);
        break;

      case VSCP_TYPE_PROTOCOL_GET_EMBEDDED_MDF: {

        vscp_event_t *pevrply = vscp_fwhlp_newEvent();
        if (NULL == pevrply) {
          rv = VSCP_ERROR_MEMORY;
          break;
        }
        if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, VSCP_MAX_DATA))) {
          vscp_fwhlp_deleteEvent(&pevrply);
          break;
        }

        // Handle missing MDF before any strlen calls
        if (NULL == pctx->pInternalMdf) {
          pevrply->sizeData = 0;
          rv                = pctx->ops->send_event(pctx, pevrply);
          vscp_fwhlp_deleteEvent(&pevrply);
          break;
        }

        uint16_t uppermax;
        uint16_t nframes;

        if (VSCP_LEVEL1 == pctx->level) {
          pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_GET_EMBEDDED_MDF_RESPONSE;
          uppermax            = 7;
          nframes             = strlen(pctx->pInternalMdf) / 6;
          if (strlen(pctx->pInternalMdf) % 6) {
            nframes++;
          }
        }
        else {

          pevrply->vscp_class = VSCP_CLASS2_PROTOCOL;
          pevrply->vscp_type  = VSCP2_TYPE_PROTOCOL_GET_EMBEDDED_MDF_RESPONSE;
          uppermax            = 511;
          nframes             = strlen(pctx->pInternalMdf) / 508;
          if (strlen(pctx->pInternalMdf) % 508) {
            nframes++;
          }
        }

        {
          uint16_t idx  = 0;
          uint32_t pos  = (VSCP_LEVEL1 == pctx->level) ? 2 : 4;
          const char *p = pctx->pInternalMdf;
          do {
            pevrply->pdata[pos] = *p;
            pos++;
            if (pos > uppermax) {
              pevrply->sizeData = uppermax + 1;
              pevrply->pdata[0] = (idx >> 8) & 0xff;
              pevrply->pdata[1] = idx & 0xff;
              if (VSCP_LEVEL2 == pctx->level) {
                pevrply->pdata[2] = (nframes >> 8) & 0xff;
                pevrply->pdata[3] = nframes & 0xff;
              }
              if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pevrply))) {
                vscp_fwhlp_deleteEvent(&pevrply);
                return rv;
              }
              pos = (VSCP_LEVEL1 == pctx->level) ? 2 : 4;
              idx++;
            }
          } while (*(++p));

          if (VSCP_LEVEL1 == pctx->level) {
            if (2 != pos) {
              pevrply->sizeData = 2 + pos - 2;
              pevrply->pdata[0] = (idx >> 8) & 0xff;
              pevrply->pdata[1] = idx & 0xff;
              if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pevrply))) {
                vscp_fwhlp_deleteEvent(&pevrply);
                return rv;
              }
            }
          }
          else {
            if (4 != pos) {
              pevrply->sizeData = 4 + pos - 4;
              pevrply->pdata[0] = (idx >> 8) & 0xff;
              pevrply->pdata[1] = idx & 0xff;
              pevrply->pdata[2] = (nframes >> 8) & 0xff;
              pevrply->pdata[3] = nframes & 0xff;
              if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pevrply))) {
                vscp_fwhlp_deleteEvent(&pevrply);
                return rv;
              }
            }
          }
        }
        vscp_fwhlp_deleteEvent(&pevrply);
      } break;

      case VSCP_TYPE_PROTOCOL_EXTENDED_PAGE_READ: {
        if ((4 == ADJSIZEV) && (pctx->nickname == EVDTA(0))) {
          rv = vscp_frmw2_extended_page_read(pctx, EVDTA(0), construct_unsigned16(EVDTA(1), EVDTA(2)), EVDTA(3), 1);
        }
        if ((5 == ADJSIZEV) && (pctx->nickname == EVDTA(0))) {
          rv =
            vscp_frmw2_extended_page_read(pctx, EVDTA(0), construct_unsigned16(EVDTA(1), EVDTA(2)), EVDTA(3), EVDTA(4));
        }
        if ((6 == ADJSIZEV) && (pctx->nickname == construct_unsigned16(EVDTA(0), EVDTA(1)))) {
          rv = vscp_frmw2_extended_page_read(pctx,
                                             construct_unsigned16(EVDTA(0), EVDTA(1)),
                                             construct_unsigned16(EVDTA(2), EVDTA(3)),
                                             EVDTA(4),
                                             EVDTA(5));
        }
      } break;

      case VSCP_TYPE_PROTOCOL_EXTENDED_PAGE_WRITE: {
        uint8_t buf[4];

        // node, page MSB, page LSB, offset and 1-4 data bytes. Without this
        // check ADJSIZEV - 4 wrapped or exceeded buf and overwrote the stack.
        if ((ADJSIZEV < 5) || (ADJSIZEV > 8)) {
          rv = VSCP_ERROR_INVALID_FRAME;
          break;
        }

        // Addressed to us? (same check as EXTENDED_PAGE_READ)
        if (pctx->nickname != EVDTA(0)) {
          return VSCP_ERROR_SUCCESS;
        }

        uint8_t cnt = (uint8_t) (ADJSIZEV - 4);

        for (int i = 0; i < cnt; i++) {
          buf[i] = EVDTA(4 + i);
        }
        rv =
          vscp_frmw2_extended_page_write(pctx, EVDTA(0), construct_unsigned16(EVDTA(1), EVDTA(2)), EVDTA(3), cnt, buf);
      } break;

      case VSCP_TYPE_PROTOCOL_GET_EVENT_INTEREST: {

        if (NULL == pctx->pEventsOfInterest) {
          // All events is of interest
          vscp_event_t *pevrply = vscp_fwhlp_newEvent();
          if (NULL == pevrply) {
            rv = VSCP_ERROR_MEMORY;
            break;
          }
          if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 0))) {
            vscp_fwhlp_deleteEvent(&pevrply);
            break;
          }
          pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
          pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_GET_EVENT_INTEREST_RESPONSE;
          if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pevrply))) {
            vscp_fwhlp_deleteEvent(&pevrply);
            return rv;
          }
          vscp_fwhlp_deleteEvent(&pevrply);
        }
        else {
          if (VSCP_LEVEL1 == pctx->level) {
            uint16_t idx = 0;
            while (pctx->pEventsOfInterest[idx]) {
              vscp_event_t *pevrply = vscp_fwhlp_newEvent();
              if (NULL == pevrply) {
                return VSCP_ERROR_MEMORY;
              }
              if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 5))) {
                vscp_fwhlp_deleteEvent(&pevrply);
                return rv;
              }
              pevrply->pdata[0] = idx; // Frame index
              pevrply->pdata[1] = (pctx->pEventsOfInterest[idx] >> 16) & 0xff;
              pevrply->pdata[2] = pctx->pEventsOfInterest[idx] & 0xff;
              pevrply->pdata[3] = (pctx->pEventsOfInterest[idx] >> 16) & 0xff;
              pevrply->pdata[4] = pctx->pEventsOfInterest[idx] & 0xff;
              if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pevrply))) {
                vscp_fwhlp_deleteEvent(&pevrply);
                return rv;
              }
              vscp_fwhlp_deleteEvent(&pevrply);
              idx++;
            }
          }
          else {
            // Level II
            uint16_t pos  = 0;
            uint16_t size = 0;

            // Find number of events
            while (pctx->pEventsOfInterest[pos]) {
              size++;
            }

            uint8_t nframes = size / 256;
            if (size % 256) {
              nframes++;
            }

            for (uint8_t idx = 0; idx < nframes; idx++) {

              vscp_event_t *pevrply = vscp_fwhlp_newEvent();
              if (NULL == pevrply) {
                return VSCP_ERROR_MEMORY;
              }
              if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, VSCP_MAX_DATA))) {
                vscp_fwhlp_deleteEvent(&pevrply);
                return rv;
              }
              pevrply->sizeData = 0; // Actual data calculated below

              for (uint16_t j = 0; j < 256; j++) {

                // If we are done
                if ((idx * 256 + j) > size) {
                  break;
                }

                pevrply->pdata[2 + j] = (pctx->pEventsOfInterest[pos + j] >> 16) & 0xffff;
                pevrply->pdata[3 + j] = pctx->pEventsOfInterest[pos + j] & 0xffff;

                pevrply->sizeData += 2;
              }

              if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pevrply))) {
                vscp_fwhlp_deleteEvent(&pevrply);
                return rv;
              }
              vscp_fwhlp_deleteEvent(&pevrply);
            }
          }
        }

      } break;
    }
  }
  // Level II
  else if (VSCP_CLASS2_PROTOCOL == pctx->vscp_class) {

    switch (pev->vscp_type) {

      /*
        Read: GUID (16), start register (4, MSB first), count (2, MSB first).
        Direct read: the same without the GUID.
      */
      case VSCP2_TYPE_PROTOCOL_READ_REGISTER:
      case VSCP2_TYPE_PROTOCOL_READ_REGISTER_DIRECT: {
        const uint16_t pos = (VSCP2_TYPE_PROTOCOL_READ_REGISTER == pev->vscp_type) ? 16 : 0;
        if (pev->sizeData < (pos + 6)) {
          return VSCP_ERROR_INVALID_FRAME;
        }
        if (pos && (0 != memcmp(pev->pdata, pctx->guid, sizeof(pctx->guid)))) {
          return VSCP_ERROR_SUCCESS; // Not to us
        }
        uint32_t startpos = construct_unsigned32(pev->pdata[pos], pev->pdata[pos + 1], pev->pdata[pos + 2], pev->pdata[pos + 3]);
        uint16_t cnt      = construct_unsigned16(pev->pdata[pos + 4], pev->pdata[pos + 5]);
        rv = vscp_frmw2_vscp2_register_read(pctx, startpos, cnt);
      } break;

      /*
        Write: GUID (16), start register (4, MSB first), data.
        Direct write: the same without the GUID.
      */
      case VSCP2_TYPE_PROTOCOL_WRITE_REGISTER:
      case VSCP2_TYPE_PROTOCOL_WRITE_REGISTER_DIRECT: {
        const uint16_t pos = (VSCP2_TYPE_PROTOCOL_WRITE_REGISTER == pev->vscp_type) ? 16 : 0;
        if (pev->sizeData < (pos + 5)) {
          return VSCP_ERROR_INVALID_FRAME;
        }
        if (pos && (0 != memcmp(pev->pdata, pctx->guid, sizeof(pctx->guid)))) {
          return VSCP_ERROR_SUCCESS; // Not to us
        }
        uint32_t startpos = construct_unsigned32(pev->pdata[pos], pev->pdata[pos + 1], pev->pdata[pos + 2], pev->pdata[pos + 3]);
        rv = vscp_frmw2_vscp2_register_write(pctx, startpos, (uint16_t) (pev->sizeData - pos - 4), &pev->pdata[pos + 4]);
      } break;

      /*
        VSCP2_TYPE_PROTOCOL_WHO_IS_THERE_RESPONSE is the answer to a Who is
        there request (CLASS1.PROTOCOL, Type=31, handled above) and is not
        answered: two nodes would answer each other forever.
      */
    }
  }

  return rv;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_setup_event
//

int
vscp_frmw2_setup_event(vscp_frmw2_firmware_context_t *pctx, vscpEvent *const pev, size_t sizeData)
{
  // Check pointers
  if (NULL == pctx || NULL == pev) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  // Check size
  if (sizeData > VSCP_MAX_DATA) {
    return VSCP_ERROR_PARAMETER;
  }

  pev->sizeData = sizeData;
  pev->pdata    = calloc(sizeData, 1);
  if (NULL == pev->pdata) {
    return VSCP_ERROR_MEMORY;
  }

  // We always use 64-bit nanosecond timestamp
  pev->head         = VSCP_PRIORITY_NORMAL | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;
  pev->year         = 0xffff;
  pev->month        = 0xff;
  pev->timestamp_ns = 0;

  // Set GUID
  vscp_frmw2_memcpy(pev->GUID, sizeof(pev->GUID), pctx->guid, sizeof(pctx->guid));

  /*!
    If level I we use the GUID as a space for the nickname
  */
  if (VSCP_LEVEL1 == pctx->level) {
    pev->GUID[14] = (pctx->nickname >> 8) & 0xff;
    pev->GUID[15] = pctx->nickname & 0xff;
  }
  pev->obid       = 0; // We dinät use obid here, so set to zero. The application can set it if needed.
  pev->vscp_class = VSCP_CLASS2_LEVEL1_PROTOCOL;
  pev->vscp_type  = VSCP2_TYPE_PROTOCOL_READ_WRITE_RESPONSE;
  pctx->ops->set_event_time(pctx, pev);

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_vscp2_register_read
//

int
vscp_frmw2_vscp2_register_read(vscp_frmw2_firmware_context_t *pctx, uint32_t startreg, uint16_t count)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  if (0 == count) {
    return VSCP_ERROR_PARAMETER;
  }

  // At most 508 registers in one response, and not past the last register
  if (count > (VSCP_MAX_DATA - 4)) {
    count = VSCP_MAX_DATA - 4;
  }
  if ((uint32_t) (count - 1) > (0xffffffff - startreg)) {
    count = (uint16_t) (0xffffffff - startreg + 1);
  }

  int rv;

  /* NOTE: This function owns ev.pdata; it is freed on all return paths. */
  vscp_event_t *pev = vscp_fwhlp_newEvent();
  if (NULL == pev) {
    return VSCP_ERROR_MEMORY;
  }
  if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pev, count + 4))) {
    vscp_fwhlp_deleteEvent(&pev);
    return rv;
  }

  // A register that can not be read reads as zero, the others are still read
  for (uint16_t i = 0; i < count; i++) {
    if (VSCP_ERROR_SUCCESS != vscp_frmw2_read_reg(pctx, startreg + i, &pev->pdata[i + 4])) {
      pev->pdata[i + 4] = 0;
    }
  }

  pev->vscp_class = VSCP_CLASS2_PROTOCOL;
  pev->vscp_type  = VSCP2_TYPE_PROTOCOL_READ_WRITE_RESPONSE;
  pev->pdata[0]   = (uint8_t) ((startreg >> 24) & 0xff);
  pev->pdata[1]   = (uint8_t) ((startreg >> 16) & 0xff);
  pev->pdata[2]   = (uint8_t) ((startreg >> 8) & 0xff);
  pev->pdata[3]   = (uint8_t) (startreg & 0xff);

  // Send event
  rv = pctx->ops->send_event(pctx, pev);
  vscp_fwhlp_deleteEvent(&pev);
  return rv;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_vscp2_register_write
//

int
vscp_frmw2_vscp2_register_write(vscp_frmw2_firmware_context_t *pctx,
                                uint32_t startreg,
                                uint16_t cnt,
                                const uint8_t *const pdata)
{
  if ((NULL == pctx) || (NULL == pdata)) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  if (0 == cnt) {
    return VSCP_ERROR_PARAMETER;
  }

  // Not past the last register
  if ((uint32_t) (cnt - 1) > (0xffffffff - startreg)) {
    cnt = (uint16_t) (0xffffffff - startreg + 1);
  }

  /*
    Each register is written as a single register write (standard registers,
    selected page, ...). A register that can not be written is skipped; the
    response has the values read back so the client sees what was written.
  */
  for (uint16_t i = 0; i < cnt; i++) {
    vscp_frmw2_write_reg(pctx, startreg + i, pdata[i]);
  }

  return vscp_frmw2_vscp2_register_read(pctx, startreg, cnt);
}

///////////////////////////////////////////////////////////////////////////////
// Multi-byte standard registers (manufacturer id/sub id, device family/type)
// are presented MSB first, as in vscp-firmware.c.
//

static uint8_t
frmw2_be32_byte(uint32_t value, uint32_t idx)
{
  return (uint8_t) ((value >> (8 * (3 - idx))) & 0xff);
}

#ifdef THIS_FIRMWARE_ENABLE_WRITE_2PROTECTED_LOCATIONS
static uint32_t
frmw2_be32_set_byte(uint32_t value, uint32_t idx, uint8_t byte)
{
  const uint32_t shift = 8 * (3 - idx);
  return (value & ~((uint32_t) 0xff << shift)) | ((uint32_t) byte << shift);
}
#endif

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_read_reg
//

int
vscp_frmw2_read_reg(vscp_frmw2_firmware_context_t *pctx, uint32_t reg, uint8_t *pval)
{
  if (NULL == pctx || NULL == pval) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv;

  // Level II standard registers below the Level I ones (0xffff0000-0xffffff7f)
  if ((VSCP_LEVEL2 == pctx->level) && (reg >= VSCP2_STD_REGISTER_START) && (reg < (VSCP_STD_REGISTER_START + ADJSTDREG))) {
    if (VSCP2_STD_REGISTER_MAX_FRAME_MSB == reg) {
      *pval = (VSCP_MAX_DATA >> 8) & 0xff;
    }
    else if (VSCP2_STD_REGISTER_MAX_FRAME_LSB == reg) {
      *pval = VSCP_MAX_DATA & 0xff;
    }
    else {
      *pval = 0; // Reserved
    }
    return VSCP_ERROR_SUCCESS;
  }

  if (reg < (VSCP_STD_REGISTER_START + ADJSTDREG)) {
    // User register
    rv = pctx->ops->read_reg(pctx, pctx->page_select, reg, pval);
    // OOB register error is OK but always read as zero
    if (VSCP_ERROR_INDEX_OOB == rv) {
      *pval = 0;
      return VSCP_ERROR_SUCCESS;
    }
    return rv;
  }

  // * * * standard registers * * *

  // Level I standard registers are 0x80-0xff and Level II ones are
  // 0xffffff80-0xffffffff. Work with the Level I offset in both cases.
  const uint32_t sreg = reg - ADJSTDREG;

  // Reserved/unimplemented standard registers read as zero
  *pval = 0;

  if (VSCP_STD_REGISTER_ALARM_STATUS == sreg) {
    // Writing/reading alarm resets it regardless of value
    *pval              = pctx->alarm_status;
    pctx->alarm_status = 0;
    // Inform app. that standard register has been set to zero
    pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_ALARM_STATUS);
  }
  else if (VSCP_STD_REGISTER_MAJOR_VERSION == sreg) {
    *pval = FRMW2_MAJOR_VERSION;
  }
  else if (VSCP_STD_REGISTER_MINOR_VERSION == sreg) {
    *pval = FRMW2_MINOR_VERSION;
  }
  else if (VSCP_STD_REGISTER_ERROR_COUNTER == sreg) {
    // Writing/reading error counter resets it regardless of value
    *pval              = pctx->errorCounter;
    pctx->errorCounter = 0;
    // Inform app that standard register has been set to zero
    pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_ERROR_COUNTER);
  }
  else if ((sreg >= VSCP_STD_REGISTER_USER_ID) && (sreg < VSCP_STD_REGISTER_USER_ID + sizeof(pctx->userId))) {
    *pval = pctx->userId[sreg - VSCP_STD_REGISTER_USER_ID];
  }
  else if ((sreg >= VSCP_STD_REGISTER_USER_MANDEV_ID) && (sreg < VSCP_STD_REGISTER_USER_MANDEV_ID + 4)) {
    *pval = frmw2_be32_byte(pctx->manufacturerId, sreg - VSCP_STD_REGISTER_USER_MANDEV_ID);
  }
  else if ((sreg >= VSCP_STD_REGISTER_USER_MANSUBDEV_ID) && (sreg < VSCP_STD_REGISTER_USER_MANSUBDEV_ID + 4)) {
    *pval = frmw2_be32_byte(pctx->manufacturerSubId, sreg - VSCP_STD_REGISTER_USER_MANSUBDEV_ID);
  }
  else if (VSCP_STD_REGISTER_NICKNAME_ID_LSB == sreg) {
    *pval = pctx->nickname & 0xff;
  }
  else if (VSCP_STD_REGISTER_NICKNAME_ID_MSB == sreg) {
    *pval = (pctx->nickname >> 8) & 0xff;
  }
  else if (VSCP_STD_REGISTER_PAGE_SELECT_MSB == sreg) {
    *pval = (pctx->page_select >> 8) & 0xff;
  }
  else if (VSCP_STD_REGISTER_PAGE_SELECT_LSB == sreg) {
    *pval = pctx->page_select & 0xff;
  }
  else if (VSCP_STD_REGISTER_FIRMWARE_MAJOR == sreg) {
    *pval = pctx->firmware_major_version;
  }
  else if (VSCP_STD_REGISTER_FIRMWARE_MINOR == sreg) {
    *pval = pctx->firmware_minor_version;
  }
  else if (VSCP_STD_REGISTER_FIRMWARE_SUBMINOR == sreg) {
    *pval = pctx->firmware_sub_minor_version;
  }
  else if (VSCP_STD_REGISTER_BOOT_LOADER == sreg) {
    *pval = pctx->bootloader_algorithm;
  }
  else if ((VSCP_STD_REGISTER_BUFFER_SIZE == sreg) || (VSCP_STD_REGISTER_PAGES_COUNT == sreg)) {
    *pval = 0; // Deprecated register value
  }
  else if ((sreg >= VSCP_STD_REGISTER_DEVICE_FAMILY) && (sreg < VSCP_STD_REGISTER_DEVICE_FAMILY + 4)) {
    *pval = frmw2_be32_byte(pctx->standard_device_family, sreg - VSCP_STD_REGISTER_DEVICE_FAMILY);
  }
  else if ((sreg >= VSCP_STD_REGISTER_DEVICE_TYPE) && (sreg < VSCP_STD_REGISTER_DEVICE_TYPE + 4)) {
    *pval = frmw2_be32_byte(pctx->standard_device_type, sreg - VSCP_STD_REGISTER_DEVICE_TYPE);
  }
  else if (VSCP_STD_REGISTER_NODE_RESET == sreg) {
    *pval = 0; // always read as zero
  }
  else if (VSCP_STD_REGISTER_FIRMWARE_CODE_MSB == sreg) {
    *pval = (pctx->firmware_device_code >> 8) & 0xff;
  }
  else if (VSCP_STD_REGISTER_FIRMWARE_CODE_LSB == sreg) {
    *pval = pctx->firmware_device_code & 0xff;
  }
  else if ((sreg >= VSCP_STD_REGISTER_GUID) && (sreg < VSCP_STD_REGISTER_GUID + sizeof(pctx->guid))) {
    *pval = pctx->guid[sreg - VSCP_STD_REGISTER_GUID];
  }
  else if ((sreg >= VSCP_STD_REGISTER_DEVICE_URL) && (sreg < VSCP_STD_REGISTER_DEVICE_URL + sizeof(pctx->mdfurl))) {
    *pval = pctx->mdfurl[sreg - VSCP_STD_REGISTER_DEVICE_URL];
  }

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_write_reg
//

int
vscp_frmw2_write_reg(vscp_frmw2_firmware_context_t *pctx, uint32_t reg, uint8_t val)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv = VSCP_ERROR_ERROR; // To handle non existent/read only registers

  // Level II standard registers below the Level I ones are read only
  if ((VSCP_LEVEL2 == pctx->level) && (reg >= VSCP2_STD_REGISTER_START) && (reg < (VSCP_STD_REGISTER_START + ADJSTDREG))) {
    return VSCP_ERROR_READ_ONLY;
  }

  if (reg < VSCP_STD_REGISTER_START + ADJSTDREG) {
    // User register - Let usr code handle. Pass the selected page, as reads do.
    rv = pctx->ops->write_reg(pctx, pctx->page_select, reg, val);
    // OOB error is OK (the register reads back as zero)
    if (VSCP_ERROR_INDEX_OOB == rv) {
      rv = VSCP_ERROR_SUCCESS;
    }
    return rv;
  }

  // * * * Standard registers * * *

  // See vscp_frmw2_read_reg
  const uint32_t sreg = reg - ADJSTDREG;

  if (VSCP_STD_REGISTER_ALARM_STATUS == sreg) {
    // Writing/reading alarm resets it regardless of value
    pctx->alarm_status = 0;
    // Inform app. that standard register has been set to zero
    rv = pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_ALARM_STATUS);
  }
  else if ((sreg >= VSCP_STD_REGISTER_USER_ID) && (sreg < VSCP_STD_REGISTER_USER_ID + sizeof(pctx->userId))) {
    pctx->userId[sreg - VSCP_STD_REGISTER_USER_ID] = val;
    // Inform app that standard register has been changes
    rv = pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_USER_ID);
  }
  else if (VSCP_STD_REGISTER_PAGE_SELECT_MSB == sreg) {
    pctx->page_select = (uint16_t) ((pctx->page_select & 0x00ff) | ((uint16_t) val << 8));
    rv                = VSCP_ERROR_SUCCESS;
  }
  else if (VSCP_STD_REGISTER_PAGE_SELECT_LSB == sreg) {
    pctx->page_select = (uint16_t) ((pctx->page_select & 0xff00) | val);
    rv                = VSCP_ERROR_SUCCESS;
  }

#ifdef THIS_FIRMWARE_ENABLE_WRITE_2PROTECTED_LOCATIONS
  // Write manufacturer id configuration information
  else if ((sreg >= VSCP_STD_REGISTER_USER_MANDEV_ID) && (sreg < VSCP_STD_REGISTER_USER_MANDEV_ID + 4)) {
    if (pctx->bEnableWriteProtectedLocations) {
      // page register must be 0xffff for writes to be possible
      if (0xffff != pctx->page_select) {
        rv = VSCP_ERROR_NOT_SUPPORTED;
      }
      else {
        pctx->manufacturerId =
          frmw2_be32_set_byte(pctx->manufacturerId, sreg - VSCP_STD_REGISTER_USER_MANDEV_ID, val);
        rv = pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_USER_MANDEV_ID);
      }
    }
  }
  else if ((sreg >= VSCP_STD_REGISTER_USER_MANSUBDEV_ID) && (sreg < VSCP_STD_REGISTER_USER_MANSUBDEV_ID + 4)) {
    if (pctx->bEnableWriteProtectedLocations) {
      // page register must be 0xffff for writes to be possible
      if (0xffff != pctx->page_select) {
        rv = VSCP_ERROR_NOT_SUPPORTED;
      }
      else {
        pctx->manufacturerSubId =
          frmw2_be32_set_byte(pctx->manufacturerSubId, sreg - VSCP_STD_REGISTER_USER_MANSUBDEV_ID, val);
        rv = pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_USER_MANSUBDEV_ID);
      }
    }
  }
  else if ((sreg >= VSCP_STD_REGISTER_GUID) && (sreg < VSCP_STD_REGISTER_GUID + sizeof(pctx->guid))) {
    if (pctx->bEnableWriteProtectedLocations) {
      // page register must be 0xffff for writes to be possible
      if (0xffff != pctx->page_select) {
        rv = VSCP_ERROR_NOT_SUPPORTED;
      }
      else {
        pctx->guid[sreg - VSCP_STD_REGISTER_GUID] = val;
        rv                                        = pctx->ops->stdreg_change(pctx, VSCP_STD_REGISTER_GUID);
      }
    }
  }
#endif
  else if (VSCP_STD_REGISTER_NODE_RESET == sreg) {

    uint32_t timer;
    timer = pctx->ops->get_milliseconds(pctx);

    if (0x55 == val) {
      pctx->timer = timer;
      rv          = VSCP_ERROR_SUCCESS;
    }
    else if (0xaa == val) {
      if ((timer - pctx->timer) < 1000) {
        pctx->timer = 0;
        if (NULL == pctx->ops->restore_defaults) {
          return VSCP_ERROR_NOT_SUPPORTED;
        }
        return pctx->ops->restore_defaults(pctx);
      }
      else {
        rv = VSCP_ERROR_TIMEOUT;
      }
    }
  }

  return rv;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_send_heartbeat
//

int
vscp_frmw2_send_heartbeat(vscp_frmw2_firmware_context_t *pctx)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  vscp_event_t *pevrply = vscp_fwhlp_newEvent();
  if (NULL == pevrply) {
    return VSCP_ERROR_MEMORY;
  }
  if (VSCP_ERROR_SUCCESS !=
      vscp_frmw2_setup_event(pctx, pevrply, (VSCP_LEVEL1 == pctx->level) ? 3 : FRMW2_HEARTBEAT_L2_MAX_DATA)) {
    vscp_fwhlp_deleteEvent(&pevrply);
    return VSCP_ERROR_MEMORY;
  }

  // Construct reply event
  if (VSCP_LEVEL1 == pctx->level) {
    pevrply->vscp_class = VSCP_CLASS1_INFORMATION;
    pevrply->vscp_type  = VSCP_TYPE_INFORMATION_NODE_HEARTBEAT;
    pevrply->pdata[0]   = pctx->index;
    pevrply->pdata[1]   = pctx->zone;
    pevrply->pdata[2]   = pctx->subzone;
  }
  else {
    // Level II: include node name in data
    pevrply->vscp_class = VSCP_CLASS2_INFORMATION;
    pevrply->vscp_type  = VSCP2_TYPE_INFORMATION_HEART_BEAT;
    /* vscp_frmw2_setup_event already zeroed VSCP_MAX_DATA bytes, so
       the destination is always null-terminated after the bounded copy. */
    vscp_frmw2_memcpy(pevrply->pdata, FRMW2_HEARTBEAT_L2_MAX_DATA, pctx->deviceName, sizeof(pctx->deviceName));
    pevrply->pdata[FRMW2_HEARTBEAT_L2_MAX_DATA - 1] = '\0'; // guarantee null termination
    pevrply->sizeData                               = (uint16_t) strlen((const char *) pevrply->pdata);
    if (!pevrply->sizeData) {
      // No device name: send with no payload (NULL pdata signals empty event)
      free(pevrply->pdata);
      pevrply->pdata = NULL;
    }
  }

  // Send event
  int result = pctx->ops->send_event(pctx, pevrply);
  vscp_fwhlp_deleteEvent(&pevrply);
  return result;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_send_caps
//

int
vscp_frmw2_send_caps(vscp_frmw2_firmware_context_t *pctx)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  /* NOTE: This function owns ev.pdata; it is freed on all return paths. */
  vscp_event_t *pev = vscp_fwhlp_newEvent();
  if (NULL == pev) {
    return VSCP_ERROR_MEMORY;
  }
  if (VSCP_ERROR_SUCCESS != vscp_frmw2_setup_event(pctx, pev, VSCP_CAPABILITY_OFFSET_NON_STD_PORTS)) {
    vscp_fwhlp_deleteEvent(&pev);
    return VSCP_ERROR_MEMORY;
  }

  // Construct reply event
  pev->vscp_class = VSCP_CLASS2_PROTOCOL;
  pev->vscp_type  = VSCP2_TYPE_PROTOCOL_HIGH_END_SERVER_CAPS;

  // Capabilities
  pev->pdata[0] = 0x40; // Node have a standard decision matrix.
  pev->pdata[1] = 0x00;
  pev->pdata[2] = 0x00;
  pev->pdata[3] = 0x00;
  pev->pdata[4] = 0x00;
  pev->pdata[5] = 0x00;
  pev->pdata[6] = 0x80; // Have VSCP TCP server with VCSP link interface.
  pev->pdata[7] = (uint8_t) ((VSCP_SERVER_CAPABILITY_IP4 | VSCP_SERVER_CAPABILITY_TWO_CONNECTIONS) & 0xff); // 0x28: IPv4, two connections (no SSL)
                        // Accepts two or more simultaneous connections on TCP/IP interface.

  // GUID
  vscp_frmw2_memcpy(pev->pdata + 8, VSCP_MAX_DATA - 8, pctx->guid, sizeof(pctx->guid));

  // ip address
  vscp_frmw2_memcpy(pev->pdata + 24, VSCP_MAX_DATA - 24, pctx->ipaddr, sizeof(pctx->ipaddr));

  // Device name
  vscp_frmw2_memcpy(pev->pdata + 40, VSCP_MAX_DATA - 40, pctx->deviceName, sizeof(pctx->deviceName));

  // Send event
  int result = pctx->ops->send_event(pctx, pev);
  vscp_fwhlp_deleteEvent(&pev);
  return result;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_send_high_end_server_probe
//

int
vscp_frmw2_send_high_end_server_probe(vscp_frmw2_firmware_context_t *pctx)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  // Construct reply event
  vscp_event_t *pev = vscp_fwhlp_newEvent();
  if (NULL == pev) {
    return VSCP_ERROR_MEMORY;
  }
  if (VSCP_ERROR_SUCCESS != vscp_frmw2_setup_event(pctx, pev, 0)) {
    vscp_fwhlp_deleteEvent(&pev);
    return VSCP_ERROR_MEMORY;
  }
  pev->vscp_class = VSCP_CLASS1_PROTOCOL;
  pev->vscp_type  = VSCP_TYPE_PROTOCOL_HIGH_END_SERVER_PROBE;

  // Send event
  int result = pctx->ops->send_event(pctx, pev);
  vscp_fwhlp_deleteEvent(&pev);
  return result;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_page_read
//

int
vscp_frmw2_page_read(vscp_frmw2_firmware_context_t *pctx, uint32_t offset, uint8_t count)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv = VSCP_ERROR_SUCCESS;
  uint8_t i;
  uint8_t seq = 0;
  uint8_t val;
  uint8_t databuf[8]; // local buffer to accumulate up to 7 register values before send

  for (i = 0; i < count; i++) {

    vscp_frmw2_read_reg(pctx, offset + i, &val);
    databuf[(i % 7) + 1] = val;

    if ((i % 7) == 6 || i == (count - 1)) {
      uint8_t nsize;
      if ((i % 7) == 6) {
        nsize = 7;
      }
      else {
        nsize = (i % 7) + 1;
      }

      vscp_event_t *prplyev = vscp_fwhlp_newEvent();
      if (NULL == prplyev) {
        rv = VSCP_ERROR_MEMORY;
        break;
      }
      if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, prplyev, nsize + 1))) {
        vscp_fwhlp_deleteEvent(&prplyev);
        break;
      }
      memcpy(&prplyev->pdata[1], &databuf[1], nsize);
      prplyev->vscp_class = VSCP_CLASS1_PROTOCOL;
      prplyev->vscp_type  = VSCP_TYPE_PROTOCOL_RW_PAGE_RESPONSE;
      prplyev->pdata[0]   = seq;

      // send the event
      rv = pctx->ops->send_event(pctx, prplyev);
      vscp_fwhlp_deleteEvent(&prplyev);

      if (VSCP_ERROR_SUCCESS != rv) {
        break;
      }

      offset++;
    }
  }

  return rv;
}

/*!
  @brief Do a level I page write

  @param offset Offset into register page
  @param count Number of registers to write
  @param buf Pointer to buffer of
  @return VSCP_ERROR_SUCCESS on success, or error code.
*/
int
vscp_frmw2_page_write(vscp_frmw2_firmware_context_t *pctx, uint32_t offset, uint8_t count, const uint8_t *const pbuf)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv;
  uint8_t i;
  uint8_t val;

  vscp_event_t *pev = vscp_fwhlp_newEvent();
  if (NULL == pev) {
    return VSCP_ERROR_MEMORY;
  }
  if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pev, VSCP_MAX_DATA))) {
    vscp_fwhlp_deleteEvent(&pev);
    return rv;
  }

  for (i = 0; i < count; i++) {

    // Write VSCP register
    if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_write_reg(pctx, offset + i, pbuf[i]))) {
      vscp_fwhlp_deleteEvent(&pev);
      return rv;
    }

    if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_read_reg(pctx, i, &val))) {
      vscp_fwhlp_deleteEvent(&pev);
      return rv;
    }

    pev->pdata[1 + i] = val;
  }

  pev->vscp_class = VSCP_CLASS1_PROTOCOL;
  pev->vscp_type  = VSCP_TYPE_PROTOCOL_RW_PAGE_RESPONSE;
  pev->sizeData   = count + 1;
  pev->pdata[0]   = 0; // index

  // send the event
  if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pev))) {
    vscp_fwhlp_deleteEvent(&pev);
    return rv;
  }

  vscp_fwhlp_deleteEvent(&pev);
  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
//  vscp_frmw2_whois_response
//

int
vscp_frmw2_whois_response(vscp_frmw2_firmware_context_t *pctx)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv;
  uint8_t i, j, k = 0;

  vscp_event_t *pev = vscp_fwhlp_newEvent();
  if (NULL == pev) {
    return VSCP_ERROR_MEMORY;
  }
  if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pev, VSCP_MAX_DATA))) {
    vscp_fwhlp_deleteEvent(&pev);
    return rv;
  }

  if (VSCP_LEVEL1 == pctx->level) {

    pev->vscp_class = VSCP_CLASS1_PROTOCOL;
    pev->vscp_type  = VSCP_TYPE_PROTOCOL_WHO_IS_THERE_RESPONSE;
    pev->sizeData   = 8;

    // Seven frames (specification, CLASS1.PROTOCOL Type=32):
    //   0-2  GUID15..GUID0, then MDF0-MDF4 in bytes 3-7 of frame 2
    //   3-6  MDF5..MDF31, and a terminating zero in byte 7 of frame 6
    // (this used to read one byte before the GUID and one byte after the
    // MDF URL)
    for (i = 0; i < 3; i++) {
      pev->pdata[0] = i;
      for (j = 1; j < 8; j++) {
        if (k < 16) {
          pev->pdata[j] = pctx->guid[15 - k++];
        }
        else {
          pev->pdata[j] = pctx->mdfurl[j - 3]; // Frame 2, bytes 3-7
        }
      }
      // send the event
      if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pev))) {
        vscp_fwhlp_deleteEvent(&pev);
        return rv;
      }
    }

    k = 5; // MDF5 is next
    for (i = 3; i < 7; i++) {
      pev->pdata[0] = i;
      for (j = 1; j < 8; j++) {
        pev->pdata[j] = (k < sizeof(pctx->mdfurl)) ? pctx->mdfurl[k] : 0;
        k++;
      }
      // send the event
      if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pev))) {
        vscp_fwhlp_deleteEvent(&pev);
        return rv;
      }
    }
  }
  // Level II
  else {
    pev->vscp_class = VSCP_CLASS2_PROTOCOL;
    pev->vscp_type  = VSCP2_TYPE_PROTOCOL_WHO_IS_THERE_RESPONSE;
    pev->sizeData   = 16 + MIN(strlen((const char *) pctx->mdfurl), 32);
    memset(pev->pdata, 9, 512);
    vscp_frmw2_memcpy(pev->pdata, VSCP_MAX_DATA, pctx->guid, sizeof(pctx->guid));
    if (pctx->mdfurl[0]) {
      vscp_frmw2_memcpy(pev->pdata + sizeof(pctx->guid),
                        VSCP_MAX_DATA - sizeof(pctx->guid),
                        pctx->mdfurl,
                        MIN(strlen((const char *) pctx->mdfurl), sizeof(pctx->mdfurl)));
    }

    // send the event
    if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pev))) {
      vscp_fwhlp_deleteEvent(&pev);
      return rv;
    }
  }
  vscp_fwhlp_deleteEvent(&pev);
  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
//  vscp_frmw2_extended_page_read
//

int
vscp_frmw2_extended_page_read(vscp_frmw2_firmware_context_t *pctx,
                              uint16_t nodeid,
                              uint16_t page,
                              uint8_t startoffset,
                              uint16_t cnt)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv;
  uint16_t page_save;
  uint8_t byte = 0;
  uint8_t bytes_this_time, cb;

  unused(nodeid);

  // Save the current page
  page_save = pctx->page_select;

  // set temporary page
  pctx->page_select = page;

  vscp_event_t *pev = vscp_fwhlp_newEvent();
  if (NULL == pev) {
    pctx->page_select = page_save;
    return VSCP_ERROR_MEMORY;
  }

  // Construct response event — single allocation
  if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pev, VSCP_MAX_DATA))) {
    pctx->page_select = page_save;
    vscp_fwhlp_deleteEvent(&pev);
    return rv;
  }
  pev->vscp_class = VSCP_CLASS1_PROTOCOL;
  pev->vscp_type  = VSCP_TYPE_PROTOCOL_EXTENDED_PAGE_RESPONSE;
  pev->pdata[0]   = 0; // index of event, this is the first
  pev->pdata[1]   = (page >> 8) & 0xff;
  pev->pdata[2]   = page & 0xff;

  do {
    // calculate bytes to transfer in this event
    if ((cnt - byte) >= 4) {
      bytes_this_time = 4;
    }
    else {
      bytes_this_time = (cnt - byte);
    }

    // define length of this event
    pev->sizeData = 4 + bytes_this_time;
    pev->pdata[3] = startoffset + byte; // first register in this event

    // Put up to four registers to data space
    for (cb = 0; cb < bytes_this_time; cb++) {
      uint8_t val;
      if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_read_reg(pctx, startoffset + byte + cb, &val))) {
        // Restore the saved page
        pctx->page_select = page_save;
        vscp_fwhlp_deleteEvent(&pev);
        return rv;
      }
      pev->pdata[(4 + cb)] = val;
    }

    // Microseconds is used for a short delay
    uint64_t tm = pctx->ops->get_timestamp(pctx);

    // send the event
    if (VSCP_ERROR_SUCCESS != (rv = pctx->ops->send_event(pctx, pev))) {
      // Restore the saved page
      pctx->page_select = page_save;
      vscp_fwhlp_deleteEvent(&pev);
      return rv;
    }

    // wait at bit before next message is sent
    // prevent overflow of bus or receiver
    // 100 usec should be sufficient, but requires separate timer
    // Compare elapsed time, not absolute time: get_timestamp() may be a
    // wrapping counter (e.g. a 32-bit micros()), and "now < tm + 100"
    // never becomes false if it wraps during the wait.
    while ((uint64_t) (pctx->ops->get_timestamp(pctx) - tm) < 100) {
      ;
    }

    // increment byte by bytes_this_time and the event number by one
    byte += bytes_this_time;

    // increment the index
    pev->pdata[0] += 1;

  } while (byte < cnt);

  // Restore the saved page
  pctx->page_select = page_save;
  vscp_fwhlp_deleteEvent(&pev);
  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
//  vscp_frmw2_extended_page_read
//

int
vscp_frmw2_extended_page_write(vscp_frmw2_firmware_context_t *pctx,
                               uint16_t nodeid,
                               uint16_t page,
                               uint8_t offset,
                               uint16_t cnt,
                               const uint8_t *const pbuf)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv = VSCP_ERROR_SUCCESS;
  uint8_t i;
  uint16_t page_save;

  // Save the current page
  page_save = pctx->page_select;

  // Assign the requested page
  pctx->page_select = page;

  for (i = 0; i < cnt; i++) {
    if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_write_reg(pctx, offset + i, pbuf[i]))) {
      pctx->page_select = page_save;
      return rv;
    }
  }

  // Restore the saved page
  pctx->page_select = page_save;

  return vscp_frmw2_extended_page_read(pctx, nodeid, page, offset, cnt);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_report_dmatrix
//

int
vscp_frmw2_report_dmatrix(vscp_frmw2_firmware_context_t *pctx)
{
  int rv;

  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  if (VSCP_LEVEL1 == pctx->level) {
    // Level I response
    vscp_event_t *pevrply = vscp_fwhlp_newEvent();
    if (NULL == pevrply) {
      return VSCP_ERROR_MEMORY;
    }
    if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 4))) {
      vscp_fwhlp_deleteEvent(&pevrply);
      return rv;
    }
    pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
    pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_GET_MATRIX_INFO_RESPONSE;
    pevrply->pdata[0]   = pctx->nDmRows;     // Size = number of DM rows
    pevrply->pdata[1]   = pctx->regOffsetDm; // Start offset in page of DM
    pevrply->pdata[2]   = (pctx->pageDm >> 8) & 0xff;
    pevrply->pdata[3]   = pctx->pageDm & 0xff;

    // send the event
    rv = pctx->ops->send_event(pctx, pevrply);
    vscp_fwhlp_deleteEvent(&pevrply);
  }
  else {
    // Level II response
    vscp_event_t *pevrply = vscp_fwhlp_newEvent();
    if (NULL == pevrply) {
      return VSCP_ERROR_MEMORY;
    }
    if (VSCP_ERROR_SUCCESS != (rv = vscp_frmw2_setup_event(pctx, pevrply, 22))) {
      vscp_fwhlp_deleteEvent(&pevrply);
      return rv;
    }
    pevrply->vscp_class = VSCP_CLASS1_PROTOCOL;
    pevrply->vscp_type  = VSCP_TYPE_PROTOCOL_GET_MATRIX_INFO_RESPONSE;

    pevrply->sizeData = 22;
    vscp_frmw2_memcpy(pevrply->pdata, VSCP_MAX_DATA, pctx->guid, sizeof(pctx->guid)); // GUID
    pevrply->pdata[16] = pctx->sizeDmRow;                                             // Row size
    pevrply->pdata[17] = pctx->nDmRows;                                               // Size = number of DM rows
    pevrply->pdata[18] = (pctx->regOffsetDm >> 24) & 0xff;
    pevrply->pdata[19] = (pctx->regOffsetDm >> 16) & 0xff;
    pevrply->pdata[20] = (pctx->regOffsetDm >> 8) & 0xff;
    pevrply->pdata[21] = pctx->regOffsetDm & 0xff;

    // send the event
    rv = pctx->ops->send_event(pctx, pevrply);
    vscp_fwhlp_deleteEvent(&pevrply);
  }

  return rv;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_feed_level1_dm
//
// oaddr  flags  class-mask  class-filter  type-mask  type-filter  action  action-parameter
//

int
vscp_frmw2_feed_level1_dm(vscp_frmw2_firmware_context_t *pctx, const vscp_event_t *const pev)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv = VSCP_ERROR_SUCCESS;

  if (pev->sizeData > 0 && NULL == pev->pdata) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  // No action callback, no actions
  if (NULL == pctx->ops || NULL == pctx->ops->dm_action) {
    return VSCP_ERROR_SUCCESS;
  }

  for (uint8_t row = 0; row < pctx->nDmRows; row++) {

    // Is the DM row enabled?
    if (LEVEL1_DM_FLAGS(row) & VSCP_LEVEL1_DM_FLAG_ENABLED) {

      // Should the originating id be checked and if so is it the same?
      if ((LEVEL1_DM_FLAGS(row) & VSCP_LEVEL1_DM_FLAG_CHECK_OADDR) && (pev->GUID[15] != LEVEL1_DM_OADDR(row))) {
        continue;
      }

      // Check if zone should match and if so if it match (255 is wildcard)
      if (LEVEL1_DM_FLAGS(row) & VSCP_LEVEL1_DM_FLAG_CHECK_ZONE) {
        if (pev->sizeData > 1 && 255 != pev->pdata[1]) {
          if (pev->pdata[1] != pctx->zone) {
            continue;
          }
        }
      }

      // Check if subzone should match and if so if it match (255 is wildcard)
      if (LEVEL1_DM_FLAGS(row) & VSCP_LEVEL1_DM_FLAG_CHECK_SUBZONE) {
        if (pev->sizeData > 2 && 255 != pev->pdata[2]) {
          if (pev->pdata[2] != pctx->subzone) {
            continue;
          }
        }
      }

      if (!((LEVEL1_DM_CLASS_FILTER(row) ^ pev->vscp_class) & LEVEL1_DM_CLASS_MASK(row)) &&
          !((LEVEL1_DM_TYPE_FILTER(row) ^ pev->vscp_type) & LEVEL1_DM_TYPE_MASK(row))) {

        // OK Trigger this action
        if (VSCP_ERROR_SUCCESS !=
            (rv = pctx->ops->dm_action(pctx, pev, LEVEL1_DM_ACTION(row), &LEVEL1_DM_ACTION_PARAM(row)))) {
          break;
        }

      } // Filter/mask
    } // Row enabled
  } // for each row
  return rv;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_feed_level2_dm
//
// control  class  type  origin  action  action-parameter
//

int
vscp_frmw2_feed_level2_dm(vscp_frmw2_firmware_context_t *pctx, const vscp_event_t *const pev)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv = VSCP_ERROR_SUCCESS;

  if (NULL == pev) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  if (pev->sizeData > 0 && NULL == pev->pdata) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  // No action callback, no actions
  if (NULL == pctx->ops || NULL == pctx->ops->dm_action) {
    return VSCP_ERROR_SUCCESS;
  }

  for (uint8_t row = 0; row < pctx->nDmRows; row++) {

    // End of matrix?
    if (LEVEL2_DM_FLAGS(row) & VSCP_LEVEL2_DM_FLAG_END_MARK) {
      break;
    }

    // Is the DM row enabled?
    if (!(LEVEL2_DM_FLAGS(row) & VSCP_LEVEL2_DM_FLAG_ENABLED)) {
      continue;
    }

    // Should the originating id be checked and if so is it the same?
    // The row is for one class and type
    if ((LEVEL2_DM_CLASS(row) != pev->vscp_class) || (LEVEL2_DM_TYPE(row) != pev->vscp_type)) {
      continue;
    }

    if ((LEVEL2_DM_FLAGS(row) & VSCP_LEVEL2_DM_FLAG_CHECK_OADDR) &&
        ((pev->GUID[0] != LEVEL2_DM_OADDR(row, 0)) || (pev->GUID[1] != LEVEL2_DM_OADDR(row, 1)) ||
         (pev->GUID[2] != LEVEL2_DM_OADDR(row, 2)) || (pev->GUID[3] != LEVEL2_DM_OADDR(row, 3)) ||
         (pev->GUID[4] != LEVEL2_DM_OADDR(row, 4)) || (pev->GUID[5] != LEVEL2_DM_OADDR(row, 5)) ||
         (pev->GUID[6] != LEVEL2_DM_OADDR(row, 6)) || (pev->GUID[7] != LEVEL2_DM_OADDR(row, 7)) ||
         (pev->GUID[8] != LEVEL2_DM_OADDR(row, 8)) || (pev->GUID[9] != LEVEL2_DM_OADDR(row, 9)) ||
         (pev->GUID[10] != LEVEL2_DM_OADDR(row, 10)) || (pev->GUID[11] != LEVEL2_DM_OADDR(row, 11)) ||
         (pev->GUID[12] != LEVEL2_DM_OADDR(row, 12)) || (pev->GUID[13] != LEVEL2_DM_OADDR(row, 13)) ||
         (pev->GUID[14] != LEVEL2_DM_OADDR(row, 14)) || (pev->GUID[15] != LEVEL2_DM_OADDR(row, 15)))) {
      continue;
    }

    // Check if index (data byte 0) should match and if so if it match (255 is wildcard)
    if (LEVEL2_DM_FLAGS(row) & VSCP_LEVEL2_DM_FLAG_CHECK_INDEX) {
      if (pev->sizeData > 0 && 255 != pev->pdata[0]) {
        if (pev->pdata[0] != pctx->index) {
          continue;
        }
      }
    }

    // Check if zone should match and if so if it match (255 is wildcard)
    if (LEVEL2_DM_FLAGS(row) & VSCP_LEVEL2_DM_FLAG_CHECK_ZONE) {
      if (pev->sizeData > 1 && 255 != pev->pdata[1]) {
        if (pev->pdata[1] != pctx->zone) {
          continue;
        }
      }
    }

    // Check if subzone should match and if so if it match (255 is wildcard)
    if (LEVEL2_DM_FLAGS(row) & VSCP_LEVEL2_DM_FLAG_CHECK_SUBZONE) {
      if (pev->sizeData > 2 && 255 != pev->pdata[2]) {
        if (pev->pdata[2] != pctx->subzone) {
          continue;
        }
      }
    }

    // OK Trigger this action
    if (VSCP_ERROR_SUCCESS !=
        (rv = pctx->ops->dm_action(pctx, pev, LEVEL2_DM_ACTION(row), &LEVEL2_DM_ACTION_PARAM(row)))) {
      break;
    }

  } // for each row
  return rv;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_frmw2_feed_dm
//

int
vscp_frmw2_feed_dm(vscp_frmw2_firmware_context_t *pctx, const vscp_event_t *const pev)
{
  if (NULL == pctx) {
    return VSCP_ERROR_INVALID_POINTER;
  }

  int rv = VSCP_ERROR_SUCCESS;

  if (NULL != pev && NULL != pctx->pDm && pctx->nDmRows) {
    // A Level II device can use Level I rows (bDmLevel1Rows), as for example
    // the Blinky demo does, so one MDF describes the matrix on all transports
    if ((VSCP_LEVEL1 == pctx->level) || pctx->bDmLevel1Rows) {
      rv = vscp_frmw2_feed_level1_dm(pctx, pev);
    }
    else {
      rv = vscp_frmw2_feed_level2_dm(pctx, pev);
    }
  }

  return rv;
}
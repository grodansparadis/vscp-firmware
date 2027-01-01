/*
  VSCP resident bootloader, algorithm 0x00, for PIC18F25K80/26K80/45K80/
  46K80/65K80/66K80 with ECAN (the processor of the CAN4VSCP Paris, Kelvin,
  Beijing and other modules). MPLAB XC8 v2 or later.

  Memory (PIC18F26K80, 64 KiB flash):
    0x0000-0x1FFF  this loader (reset vector, interrupt vectors redirected)
    0x2000-0xFEFF  the application, linked with --codeoffset=0x2000
                   (223 VSCP blocks of 256 bytes)
    0xFFC0-0xFFFF  metadata row: magic, image size and CRC-CCITT

  Data EEPROM (the layout the CAN4VSCP firmware already uses):
    0x00  boot flag. 0xFF (VSCP_BOOT_FLAG) = start the loader
    0x01  node nickname
    0x11  GUID, 16 bytes, MSB first

  At reset the loader starts the application if the boot flag is clear
  and the image in flash matches its metadata. Otherwise it stays, sends
  a BOOT ACK (so an uploader that sent ENTER to the application can go
  on) and waits for an upload. CAN: 125 kbit/s, 40 MHz (10 MHz crystal
  with 4x PLL), CAN on RB2/RB3, as on the CAN4VSCP modules.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include <xc.h>

#include <string.h>

#include "vscp_boot_resident.h"

/* ---- Configuration ---- */

#ifndef APP_BASE
#define APP_BASE 0x2000ul
#endif
#ifndef FLASH_END
#define FLASH_END 0x10000ul /* PIC18F26K80/46K80/66K80; 0x8000 for the 25K80/45K80/65K80 */
#endif
#define META_BASE (FLASH_END - 64u)
#define APP_CAPACITY ((META_BASE - APP_BASE) / VSCP_BOOT_BLOCK_SIZE * VSCP_BOOT_BLOCK_SIZE)

#ifndef EE_BOOT_FLAG
#define EE_BOOT_FLAG 0x00
#endif
#ifndef EE_NICKNAME
#define EE_NICKNAME 0x01
#endif
#ifndef EE_GUID
#define EE_GUID 0x11
#endif
#define VSCP_BOOT_FLAG 0xff

#define META_MAGIC 0xb007u

/* VSCP priority of the replies (0 highest, 7 lowest) */
#define REPLY_PRIORITY 3u

/* Same as the CAN4VSCP modules: see the file header */
#pragma config SOSCSEL = DIG, RETEN = OFF, INTOSCSEL = HIGH, XINST = OFF
#pragma config FOSC = HS2, PLLCFG = ON
#pragma config WDTPS = 1048576, BOREN = SBORDIS, BORV = 0
#pragma config CANMX = PORTB, MSSPMSK = MSK7, MCLRE = ON
#pragma config STVREN = ON, BBSIZ = BB2K, WDTEN = ON

/* The application's interrupt vectors */
asm("PSECT intredirect,class=CODE,abs,ovrld,delta=1");
asm("ORG 0x08");
asm("GOTO 0x2008");
asm("ORG 0x18");
asm("GOTO 0x2018");

/* ---- Data EEPROM ---- */

static uint8_t
ee_read(uint16_t address)
{
  EEADRH          = (uint8_t) (address >> 8);
  EEADR           = (uint8_t) address;
  EECON1bits.EEPGD = 0;
  EECON1bits.CFGS  = 0;
  EECON1bits.RD    = 1;
  return EEDATA;
}

static void
ee_write(uint16_t address, uint8_t value)
{
  EEADRH           = (uint8_t) (address >> 8);
  EEADR            = (uint8_t) address;
  EEDATA           = value;
  EECON1bits.EEPGD = 0;
  EECON1bits.CFGS  = 0;
  EECON1bits.WREN  = 1;
  EECON2           = 0x55;
  EECON2           = 0xaa;
  EECON1bits.WR    = 1;
  while (EECON1bits.WR) {
  }
  EECON1bits.WREN = 0;
}

/* ---- Program flash ---- */

static void
set_tblptr(uint32_t address)
{
  TBLPTRU = (uint8_t) (address >> 16);
  TBLPTRH = (uint8_t) (address >> 8);
  TBLPTRL = (uint8_t) address;
}

static uint8_t
flash_read(uint32_t address)
{
  set_tblptr(address);
  asm("TBLRD*");
  return TABLAT;
}

/* The unlock sequence; interrupts are never enabled in the loader */
static void
flash_unlock_and_go(void)
{
  EECON2        = 0x55;
  EECON2        = 0xaa;
  EECON1bits.WR = 1;
  NOP();
}

/* Erase the 64-byte row at address */
static void
flash_erase_row(uint32_t address)
{
  set_tblptr(address);
  EECON1 = 0x94; /* EEPGD, WREN, FREE */
  flash_unlock_and_go();
  EECON1bits.WREN = 0;
}

/* Write one erased 64-byte row through the holding registers */
static void
flash_write_row(uint32_t address, const uint8_t *data)
{
  uint8_t i;
  set_tblptr(address);
  for (i = 0; i < 64; ++i) {
    TABLAT = data[i];
    asm("TBLWT*+");
  }
  set_tblptr(address); /* any address in the row */
  EECON1 = 0x84;       /* EEPGD, WREN */
  flash_unlock_and_go();
  EECON1bits.WREN = 0;
}

static bool
flash_verify(uint32_t address, const uint8_t *data, uint16_t size)
{
  uint16_t i;
  for (i = 0; i < size; ++i) {
    if (flash_read(address + i) != data[i]) {
      return false;
    }
  }
  return true;
}

static uint16_t
image_crc(uint32_t size)
{
  uint16_t crc = 0xffff;
  uint32_t i;
  uint8_t b;
  for (i = 0; i < size; ++i) {
    b = flash_read(APP_BASE + i);
    crc = vscp_boot_crc16(crc, &b, 1);
    if (!(i & 0xfff)) {
      CLRWDT();
    }
  }
  return crc;
}

/* Metadata row: magic (2), size (4), CRC (2), little-endian */
static bool
application_valid(void)
{
  uint8_t m[8];
  uint8_t i;
  uint32_t size;
  for (i = 0; i < 8; ++i) {
    m[i] = flash_read(META_BASE + i);
  }
  size = (uint32_t) m[2] | (uint32_t) m[3] << 8 | (uint32_t) m[4] << 16 | (uint32_t) m[5] << 24;
  if ((m[0] | (uint16_t) m[1] << 8) != META_MAGIC || !size || size > APP_CAPACITY) {
    return false;
  }
  /* An erased reset vector: nothing to start */
  if (flash_read(APP_BASE) == 0xff && flash_read(APP_BASE + 1) == 0xff) {
    return false;
  }
  return image_crc(size) == (m[6] | (uint16_t) m[7] << 8);
}

static bool
port_begin(void *ctx)
{
  (void) ctx;
  flash_erase_row(META_BASE); /* the old image is invalid from now on */
  return flash_read(META_BASE) == 0xff && flash_read(META_BASE + 1) == 0xff;
}

static bool
port_write(void *ctx, uint32_t offset, const uint8_t *block)
{
  uint8_t r;
  const uint32_t address = APP_BASE + offset;
  (void) ctx;
  if (offset + VSCP_BOOT_BLOCK_SIZE > APP_CAPACITY) {
    return false;
  }
  for (r = 0; r < VSCP_BOOT_BLOCK_SIZE / 64; ++r) {
    flash_erase_row(address + r * 64u);
    flash_write_row(address + r * 64u, block + r * 64u);
    CLRWDT();
  }
  return flash_verify(address, block, VSCP_BOOT_BLOCK_SIZE);
}

static bool
port_commit(void *ctx, uint32_t size, uint16_t crc)
{
  uint8_t row[64];
  (void) ctx;
  (void) crc;
  memset(row, 0xff, sizeof row);
  row[0] = (uint8_t) META_MAGIC;
  row[1] = (uint8_t) (META_MAGIC >> 8);
  row[2] = (uint8_t) size;
  row[3] = (uint8_t) (size >> 8);
  row[4] = (uint8_t) (size >> 16);
  row[5] = (uint8_t) (size >> 24);
  /* The CRC of what is in flash now, not what was sent */
  crc    = image_crc(size);
  row[6] = (uint8_t) crc;
  row[7] = (uint8_t) (crc >> 8);
  flash_write_row(META_BASE, row);
  if (!application_valid()) {
    return false;
  }
  ee_write(EE_BOOT_FLAG, 0x00);
  return true;
}

static const vscp_boot_flash_t port_flash = { 0, APP_CAPACITY, port_begin, port_write, port_commit };

/* ---- ECAN, legacy mode 0 ---- */

static void
can_init(void)
{
  TRISBbits.TRISB2 = 0; /* CANTX */
  TRISBbits.TRISB3 = 1; /* CANRX */
  CANCON           = 0x80; /* configuration mode */
  while ((CANSTAT & 0xe0) != 0x80) {
  }
  ECANCON = 0x00; /* mode 0 */
  /* 125 kbit/s at 40 MHz: BRP 10, prop 5, phase 8 + 2, sampled three times */
  BRGCON1 = 0x09;
  BRGCON2 = 0xfc;
  BRGCON3 = 0x01;
  CIOCON  = 0x20; /* drive TX high when recessive */
  /* Both buffers take every extended frame */
  RXM0SIDH = RXM0SIDL = RXM0EIDH = RXM0EIDL = 0;
  RXM1SIDH = RXM1SIDL = RXM1EIDH = RXM1EIDL = 0;
  RXB0CON  = 0x44; /* extended only, double buffer into RXB1 */
  RXB1CON  = 0x40;
  CANCON   = 0x00; /* normal mode */
  while ((CANSTAT & 0xe0) != 0x00) {
  }
}

static bool
can_read(vscp_boot_event_t *ev)
{
  uint8_t sidh, sidl, eidh, eidl, dlc, i;
  volatile uint8_t *d;
  if (RXB0CONbits.RXFUL) {
    sidh = RXB0SIDH;
    sidl = RXB0SIDL;
    eidh = RXB0EIDH;
    eidl = RXB0EIDL;
    dlc  = RXB0DLC;
    d    = &RXB0D0;
    for (i = 0; i < 8; ++i) {
      ev->data[i] = d[i];
    }
    RXB0CONbits.RXFUL = 0;
  }
  else if (RXB1CONbits.RXFUL) {
    sidh = RXB1SIDH;
    sidl = RXB1SIDL;
    eidh = RXB1EIDH;
    eidl = RXB1EIDL;
    dlc  = RXB1DLC;
    d    = &RXB1D0;
    for (i = 0; i < 8; ++i) {
      ev->data[i] = d[i];
    }
    RXB1CONbits.RXFUL = 0;
  }
  else {
    return false;
  }
  if (!(sidl & 0x08) || (dlc & 0x40)) {
    return false; /* standard frame or remote request: not VSCP */
  }
  /* 29-bit id: priority(3) hard-coded(1) class(9) type(8) nickname(8) */
  ev->sender     = eidl;
  ev->type       = eidh;
  /* SIDH = id 28..21, SIDL = id 20..18 and 17..16, EIDH = id 15..8, EIDL = id 7..0 */
  ev->vscp_class = (uint16_t) ((sidh & 0x0fu) << 5);
  ev->vscp_class |= (uint16_t) ((sidl >> 5) << 2);
  ev->vscp_class |= (uint16_t) (sidl & 0x03u);
  ev->size       = dlc & 0x0f;
  if (ev->size > 8) {
    ev->size = 8;
  }
  return true;
}

static void
can_send(void *ctx, const vscp_boot_event_t *ev)
{
  /* id bits: 28..26 priority, 25 hard-coded (0), 24..16 class, 15..8 type, 7..0 nickname */
  const uint32_t id = ((uint32_t) REPLY_PRIORITY << 26) | ((uint32_t) (ev->vscp_class & 0x1ff) << 16) |
                      ((uint32_t) (ev->type & 0xff) << 8) | ev->sender;
  volatile uint8_t *d = &TXB0D0;
  uint8_t i;
  (void) ctx;
  while (TXB0CONbits.TXREQ) {
    CLRWDT();
  }
  TXB0SIDH = (uint8_t) (id >> 21);
  TXB0SIDL = (uint8_t) (((id >> 13) & 0xe0) | 0x08 | ((id >> 16) & 0x03));
  TXB0EIDH = (uint8_t) (id >> 8);
  TXB0EIDL = (uint8_t) id;
  TXB0DLC  = ev->size;
  for (i = 0; i < ev->size; ++i) {
    d[i] = ev->data[i];
  }
  TXB0CONbits.TXREQ = 1;
}

static void
can_flush(void)
{
  while (TXB0CONbits.TXREQ) {
    CLRWDT();
  }
}

/* ---- Millisecond clock: Timer0, 16 bit, 1:8 = 1.25 MHz at 40 MHz ---- */

static uint32_t now_ms;
static uint16_t last_tick;

static void
clock_init(void)
{
  T0CON = 0x82; /* on, 16 bit, internal clock, prescaler 1:8 */
}

static void
clock_update(void)
{
  uint16_t tick = TMR0L;
  tick |= (uint16_t) TMR0H << 8;
  while ((uint16_t) (tick - last_tick) >= 1250u) {
    last_tick += 1250u;
    ++now_ms;
  }
}

/* ---- Main ---- */

static vscp_boot_resident_t boot;

static void
start_application(void)
{
  asm("GOTO 0x2000");
}

void
main(void)
{
  uint8_t guid[16];
  uint8_t i;
  vscp_boot_event_t ev;
  bool requested;
  bool was_active;

  requested = ee_read(EE_BOOT_FLAG) == VSCP_BOOT_FLAG;
  if (!requested && application_valid()) {
    start_application();
  }

  for (i = 0; i < 16; ++i) {
    guid[i] = ee_read(EE_GUID + i);
  }
  clock_init();
  can_init();
  vscp_boot_resident_init(&boot, ee_read(EE_NICKNAME), guid, can_send, 0, &port_flash, VSCP_BOOT_SUM_OF_BLOCKS);

  /* The uploader that sent ENTER to the application waits for this BOOT ACK */
  vscp_boot_resident_start(&boot, VSCP_BOOT_OWNER_ANY, now_ms);

  was_active = true;
  for (;;) {
    CLRWDT();
    clock_update();
    if (can_read(&ev)) {
      /* Page select is 0 in the loader; allow_enter: the boot flag or no valid image */
      if (vscp_boot_resident_receive(&boot, &ev, 0, true, now_ms) == VSCP_BOOT_RESET_AFTER_TX) {
        can_flush();
        RESET();
      }
    }
    else {
      vscp_boot_resident_poll(&boot, now_ms);
    }
    /* The session ended without a new image: go back to a valid application */
    if (was_active && !boot.active) {
      if (application_valid()) {
        ee_write(EE_BOOT_FLAG, 0x00);
        RESET();
      }
    }
    was_active = boot.active;
  }
}

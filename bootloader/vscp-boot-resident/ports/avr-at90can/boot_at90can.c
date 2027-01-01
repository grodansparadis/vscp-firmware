/*
  VSCP resident bootloader, algorithm 0x00, for the AT90CAN32/64/128
  (the processor of the VSCP AVR reference nodes in ../../../avr).
  avr-gcc with avr-libc, or MPLAB XC8 for AVR.

  Memory (AT90CAN128, 128 KiB flash, BOOTSZ = 4096 words, BOOTRST on):
    0x00000-0x1DEFF  the application, linked as usual at address 0
                     (479 VSCP blocks of 256 bytes, one flash page each)
    0x1DF00-0x1DFFF  metadata page: magic, image size and CRC-CCITT
    0x1E000-0x1FFFF  this loader (link with -Wl,--section-start=.text=0x1E000)
  For the AT90CAN64 use FLASH_BOOT=0xE000, for the AT90CAN32 0x6000.

  EEPROM (the layout of the VSCP AVR firmware):
    0x00  boot flag. 0xFF (VSCP_BOOT_FLAG) = start the loader
    0x01  node nickname
    0x11  GUID, 16 bytes, MSB first

  At reset the loader starts the application if the boot flag is clear
  and the image matches its metadata. Otherwise it stays, sends a BOOT
  ACK and waits for an upload. CAN: 125 kbit/s at 16 MHz.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include <avr/boot.h>
#include <avr/eeprom.h>
#include <avr/io.h>
#include <avr/pgmspace.h>
#include <avr/wdt.h>

#include <string.h>

#include "vscp_boot_resident.h"

/* ---- Configuration ---- */

#ifndef FLASH_BOOT
#define FLASH_BOOT 0x1E000ul /* AT90CAN128 with an 8 KiB boot section */
#endif
#define META_BASE    (FLASH_BOOT - SPM_PAGESIZE)
#define APP_CAPACITY (META_BASE / VSCP_BOOT_BLOCK_SIZE * VSCP_BOOT_BLOCK_SIZE)

#if SPM_PAGESIZE != 256
#error "The port writes one VSCP block as one 256-byte flash page"
#endif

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
#define META_MAGIC     0xb007u
#define REPLY_PRIORITY 3u

/* CAN bit timing, 125 kbit/s at 16 MHz (AT90CAN datasheet table) */
#ifndef CAN_BT1
#define CAN_BT1 0x0e
#define CAN_BT2 0x0c
#define CAN_BT3 0x37
#endif

/* ---- Flash ---- */

static uint8_t
flash_read(uint32_t address)
{
#if FLASHEND > 0xffff
  return pgm_read_byte_far(address);
#else
  return pgm_read_byte((uint16_t) address);
#endif
}

/* Erase and write one 256-byte page, then read it back */
static bool
flash_write_page(uint32_t address, const uint8_t *data)
{
  uint16_t i;
  eeprom_busy_wait();
  boot_page_erase_safe(address);
  for (i = 0; i < SPM_PAGESIZE; i += 2) {
    boot_page_fill_safe(address + i, (uint16_t) (data[i] | (uint16_t) data[i + 1] << 8));
  }
  boot_page_write_safe(address);
  boot_rww_enable_safe();
  for (i = 0; i < SPM_PAGESIZE; ++i) {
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
    b   = flash_read(i);
    crc = vscp_boot_crc16(crc, &b, 1);
    if (!(i & 0xfff)) {
      wdt_reset();
    }
  }
  return crc;
}

/* Metadata page: magic (2), size (4), CRC (2), little-endian */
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
  if (flash_read(0) == 0xff && flash_read(1) == 0xff) {
    return false; /* no reset vector */
  }
  return image_crc(size) == (m[6] | (uint16_t) m[7] << 8);
}

static bool
port_begin(void *ctx)
{
  (void) ctx;
  /* The old image is invalid from now on */
  eeprom_busy_wait();
  boot_page_erase_safe(META_BASE);
  boot_spm_busy_wait();
  boot_rww_enable_safe();
  return flash_read(META_BASE) == 0xff && flash_read(META_BASE + 1) == 0xff;
}

static bool
port_write(void *ctx, uint32_t offset, const uint8_t *block)
{
  (void) ctx;
  if (offset + VSCP_BOOT_BLOCK_SIZE > APP_CAPACITY) {
    return false;
  }
  wdt_reset();
  return flash_write_page(offset, block);
}

static uint8_t page[SPM_PAGESIZE];

static bool
port_commit(void *ctx, uint32_t size, uint16_t crc)
{
  (void) ctx;
  (void) crc;
  memset(page, 0xff, sizeof page);
  page[0] = (uint8_t) META_MAGIC;
  page[1] = (uint8_t) (META_MAGIC >> 8);
  page[2] = (uint8_t) size;
  page[3] = (uint8_t) (size >> 8);
  page[4] = (uint8_t) (size >> 16);
  page[5] = (uint8_t) (size >> 24);
  crc     = image_crc(size); /* what is in flash now */
  page[6] = (uint8_t) crc;
  page[7] = (uint8_t) (crc >> 8);
  if (!flash_write_page(META_BASE, page) || !application_valid()) {
    return false;
  }
  eeprom_update_byte((uint8_t *) EE_BOOT_FLAG, 0x00);
  return true;
}

static const vscp_boot_flash_t port_flash = { 0, APP_CAPACITY, port_begin, port_write, port_commit };

/* ---- CAN: MOb 0 transmits, MObs 1 and 2 receive extended frames ---- */

#define MOB_TX 0

static void
mob_receive(uint8_t mob)
{
  CANPAGE  = (uint8_t) (mob << MOBNB0);
  CANSTMOB = 0;
  CANIDT1 = CANIDT2 = CANIDT3 = CANIDT4 = 0;
  CANIDM1 = CANIDM2 = CANIDM3 = 0;
  CANIDM4  = (1 << IDEMSK); /* any id, extended only */
  CANCDMOB = (1 << CONMOB1) | (1 << IDE) | 8;
}

static void
can_init(void)
{
  uint8_t mob;
  CANGCON = (1 << SWRES);
  for (mob = 0; mob < 15; ++mob) {
    CANPAGE  = (uint8_t) (mob << MOBNB0);
    CANSTMOB = 0;
    CANCDMOB = 0;
  }
  CANBT1 = CAN_BT1;
  CANBT2 = CAN_BT2;
  CANBT3 = CAN_BT3;
  mob_receive(1);
  mob_receive(2);
  CANGCON = (1 << ENASTB);
  while (!(CANGSTA & (1 << ENFG))) {
  }
}

static bool
can_read(vscp_boot_event_t *ev)
{
  uint8_t mob, i;
  for (mob = 1; mob <= 2; ++mob) {
    CANPAGE = (uint8_t) (mob << MOBNB0);
    if (CANSTMOB & (1 << RXOK)) {
      /* IDT1 = id 28..21, IDT2 = 20..13, IDT3 = 12..5, IDT4 = 4..0 << 3 */
      const uint32_t id = (uint32_t) CANIDT1 << 21 | (uint32_t) CANIDT2 << 13 | (uint32_t) CANIDT3 << 5 |
                          (CANIDT4 >> 3);
      const bool rtr = CANIDT4 & (1 << RTRTAG);
      ev->size       = CANCDMOB & 0x0f;
      if (ev->size > 8) {
        ev->size = 8;
      }
      for (i = 0; i < 8; ++i) {
        ev->data[i] = CANMSG; /* the index increments */
      }
      ev->vscp_class = (uint16_t) ((id >> 16) & 0x1ff);
      ev->type       = (uint8_t) (id >> 8);
      ev->sender     = (uint8_t) id;
      mob_receive(mob);
      if (!rtr) {
        return true;
      }
    }
  }
  return false;
}

static void
can_flush(void)
{
  CANPAGE = MOB_TX << MOBNB0;
  while ((CANCDMOB & ((1 << CONMOB1) | (1 << CONMOB0))) && !(CANSTMOB & ((1 << TXOK) | (1 << AERR) | (1 << BERR)))) {
    wdt_reset();
  }
  CANCDMOB = 0;
  CANSTMOB = 0;
}

static void
can_send(void *ctx, const vscp_boot_event_t *ev)
{
  const uint32_t id = ((uint32_t) REPLY_PRIORITY << 26) | ((uint32_t) (ev->vscp_class & 0x1ff) << 16) |
                      ((uint32_t) (ev->type & 0xff) << 8) | ev->sender;
  uint8_t i;
  (void) ctx;
  can_flush(); /* one frame at a time keeps the order */
  CANIDT1 = (uint8_t) (id >> 21);
  CANIDT2 = (uint8_t) (id >> 13);
  CANIDT3 = (uint8_t) (id >> 5);
  CANIDT4 = (uint8_t) (id << 3);
  for (i = 0; i < ev->size; ++i) {
    CANMSG = ev->data[i];
  }
  CANCDMOB = (1 << CONMOB0) | (1 << IDE) | ev->size;
}

/* ---- Millisecond clock: Timer1, 1:64 = 250 kHz at 16 MHz ---- */

static uint32_t now_ms;
static uint16_t last_tick;

static void
clock_update(void)
{
  const uint16_t tick = TCNT1;
  while ((uint16_t) (tick - last_tick) >= 250u) {
    last_tick += 250u;
    ++now_ms;
  }
}

/* ---- Main ---- */

static vscp_boot_resident_t boot;

/*
  After a watchdog reset the watchdog stays on with its shortest timeout:
  turn it off before anything else (the image check takes longer).
*/
__attribute__((naked, used, section(".init3"))) static void
watchdog_off(void)
{
  MCUSR = 0;
  wdt_disable();
}

static void
reset_now(void)
{
  wdt_enable(WDTO_15MS);
  for (;;) {
  }
}

__attribute__((noreturn)) static void
start_application(void)
{
  wdt_reset();
  MCUCR = (1 << IVCE); /* interrupt vectors in the application section */
  MCUCR = 0;
  __asm__ __volatile__("jmp 0" ::);
  for (;;) {
  }
}

int
main(void)
{
  uint8_t guid[16];
  uint8_t i;
  vscp_boot_event_t ev;
  bool was_active;

  wdt_reset();
  if (eeprom_read_byte((const uint8_t *) EE_BOOT_FLAG) != VSCP_BOOT_FLAG && application_valid()) {
    start_application();
  }

  /* Interrupts stay off in the loader; its vectors are not used */
  for (i = 0; i < 16; ++i) {
    guid[i] = eeprom_read_byte((const uint8_t *) (uint16_t) (EE_GUID + i));
  }
  TCCR1A = 0;
  TCCR1B = (1 << CS11) | (1 << CS10);
  can_init();
  vscp_boot_resident_init(&boot,
                          eeprom_read_byte((const uint8_t *) EE_NICKNAME),
                          guid,
                          can_send,
                          0,
                          &port_flash,
                          VSCP_BOOT_SUM_OF_BLOCKS);

  /* The uploader that sent ENTER to the application waits for this BOOT ACK */
  vscp_boot_resident_start(&boot, VSCP_BOOT_OWNER_ANY, now_ms);
  was_active = true;

  for (;;) {
    wdt_reset();
    clock_update();
    if (can_read(&ev)) {
      if (vscp_boot_resident_receive(&boot, &ev, 0, true, now_ms) == VSCP_BOOT_RESET_AFTER_TX) {
        can_flush();
        reset_now();
      }
    }
    else {
      vscp_boot_resident_poll(&boot, now_ms);
    }
    /* The session ended without a new image: go back to a valid application */
    if (was_active && !boot.active && application_valid()) {
      eeprom_update_byte((uint8_t *) EE_BOOT_FLAG, 0x00);
      reset_now();
    }
    was_active = boot.active;
  }
}

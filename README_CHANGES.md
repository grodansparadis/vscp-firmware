# Changes in vscp-firmware

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made. When a release is
tagged, rename **Unreleased** to the version and date, and start a new
**Unreleased** section above it.

## Unreleased

- Docs: link to the documentation at the top of the README
- vscp-firmware-level2: the optional callbacks `restore_defaults`, `enter_bootloader`, `feed_watchdog` and `dm_action` may be NULL, as the header and docs say. They were called without a check, so a node without them crashed on drop nickname/reset device, a write to the restore defaults register, enter boot loader mode or a matching decision matrix row. Now: no restore (the register answers `VSCP_ERROR_NOT_SUPPORTED`), a NACK for enter boot loader, no watchdog feed and no decision matrix actions
- bootloader/: the nine zip files the packages were unpacked from are removed (the unpacked folders hold the same files, plus the host test hooks in the two STM32F103 flash files). The docs describe the VSCP library uploader as it is now: it sends ACTIVATE NEW IMAGE and sends ENTER BOOT LOADER again when unanswered
- New `bootloader/` folder (from the bootloader zip files, now unpacked): resident loaders for the STM32F103 (C and C++), an ESP32 OTA component, and bridges that update targets through their factory loaders: STM32 USART ROM (AN3155), Kinetis KL27 ROM, Gecko XMODEM, nRF52 Secure DFU (nrfutil), RP2040/RP2350 (picotool), LPC55S69, Arduino Due, Renesas RA4M1, CH32V307 (vendor tools) and MSP430FR5969 (UART BSL). All speak the VSCP bootloader protocol (algorithm 0). bootloader/README.md and docs/vscp-bootloaders.md describe them, the protocol, and that the VSCP library uploader (VSCP Works) does not send ACTIVATE NEW IMAGE yet
- New `bootloader/vscp-boot-resident`: a portable C99 resident loader core with ports for the PIC18F K80 family (ECAN, the CAN4VSCP modules; XC8) and the AT90CAN32/64/128 (avr-gcc/XC8). The loader sends ACK BOOT LOADER when the application starts it, which the uploader waits for after its single ENTER BOOT LOADER
- Bootloader host tests (`bootloader/tests`, CMake/CTest): a simulated uploader with the VSCP library's sequence and a shared protocol suite run against every loader, fake flash/HAL/ESP-IDF OTA, simulated STM32 ROM, KL27 ROM, Gecko XMODEM and MSP430 BSL targets, and a fake tool for the tool back ends. Run in CI
- Class and type headers (src and arduino): CLASS1.ENERGY_STATUS (108: Type=1 Energy price, Type=2 Energy prices published) and CLASS2.LEVEL1.ENERGY_STATUS (620), from vscp-classes
- level2: proxy events (CLASS2.LEVEL1.PROTOCOL, class 512, the Level I protocol event with the interface GUID in front of the data) were never handled: `vscp_frmw2_work()` worked out the Level I class and data offset, but the protocol, nickname discovery and nickname wait handlers checked the class of the event itself. A new `frmw2_level1_view()` sets the class and offset, and every handler calls it, so a handler called directly no longer uses the offset an earlier proxy event left in the context. A proxy event too short for the interface GUID is ignored. Tests added

## v26.12.6 - 2026-12-15

- aes: `getRandomIV()` always returned 0 on ESP32 (ESP-IDF has no `/dev/urandom`), so every encryption that left the IV to the library failed: `vscp_fwhlp_encryptFrame()` with a NULL IV (PSA and AES backends), the authenticated frames (`vscp_fwhlp_encryptFrameV1()`, `vscp_fwhlp_encodeAuthenticatedFrame()`) and the binary protocol's authenticated frames. It now uses the hardware RNG (`esp_fill_random()`) when `ESP_PLATFORM` is defined, and returns 0 for a NULL buffer. Tests added
- New module `vscp-can4vscp-adapter` (src/vscp-can4vscp-adapter.c/.h): the adapter (microcontroller) end of the CAN4VSCP serial protocol used by the vscpl1drv-can4vscp driver. Decodes host frames, carries out commands and configuration, passes CAN frames both ways (multi frames and timestamps), all hardware access through callbacks. Never transmits when the CAN interface is closed or listen only. Builds with XC8 v4 for PIC18. Tests and docs/vscp-can4vscp-adapter.md added
- helper: `vscp_fwhlp_getMeasurementSensorIndex()`, `_getMeasurementZone()` and `_getMeasurementSubZone()` for CLASS1.MEASUREZONE/SETVALUEZONE (and the Level II classes 577/597): the length check was reversed, so a valid event gave -1/0/0 and a short one was read past its data; the subzone was never read (always 0). The sensor index of CLASS2.LEVEL1.MEASUREMENT (522) with only the GUID is now -1 (it read past the data). Tests added (#20)

## v26.12.0 - 2026-12-01

- level2, Level II register access (CLASS2.PROTOCOL): Read/Write Register were answered for any GUID, now only for the node's GUID; reading the Level I standard registers (0xffffff80 + 128) answered nothing because the end address wrapped to 0; a read stopped at the first register the application could not read (it now reads as zero); a write went straight to the application, so standard registers (user id, page select, ...) could not be written; Read/Write Register Direct (types 43/44) and the max frame size registers (0xffff0000/1) added; Who is there response (type 32) was answered, so two nodes answered each other forever. Tests added
- level2, Level I nickname discovery with a segment controller: Set Nickname for an unassigned node (old nickname 0xff) was never accepted (compared with 0xffff); after it was accepted the node stayed in the pre-active state (it never handled events); when the segment controller did not assign a nickname in time the node took nickname 1 instead of probing for a free one. Tests added
- level2: the capabilities event (CLASS2.PROTOCOL 1024/20) no longer claims SSL support: byte 7 is 0x28 (IPv4, two connections), it was 0x38
- docs: Level II firmware, link protocol and fifo pages brought up to date with the code (context field names, decision matrix row formats, `vscp_frmw2_setup_event()`, `vscp_link_parser()`, the `ops` callbacks, who frees events); docs index lists all pages and where to start; link protocol callback checklist uses the `ops` fields
- link protocol: `setguid` answered with a parameter error when the GUID was set; it now answers `+OK`
- helper: the JSON parsers also read `vscpObId` (the obid was only read from `obid`). JSON is written with the short keys (`head`, `class`, `type`, `obid`, `guid`, `data`, ...) and read with either those or the `vscpHead`, `vscpClass`, ... keys
- fifo: `vscp_fifo_clear()` now deletes the queued events; before it only dropped the pointers (a leak), and its check of the event data was reversed so the data was never freed
- helper: `vscp_fwhlp_create_json()`/`_ex()` wrote the timestamp with `%llx`, which newlib-nano prints as "lx"; it is now written as two 32-bit halves. For Unix ns events the date/time is taken from the timestamp (it was printed from the unset 0xffff/0xff fields)
- level2: Level II decision matrix fixes: rows now match the event class and type (they triggered on every event); the 32-bit control word is read from byte 0 (it was read from byte 1, so no flag was seen right); the origin check uses VSCP_LEVEL2_DM_FLAG_CHECK_OADDR (it used the Level I value); the index is matched against data byte 0 (it used byte 1); a NULL event is refused
- level2: new `bDmLevel1Rows` in the context: a Level II device can use Level I (8-byte) decision matrix rows, as the Blinky MDF describes
- demos/blinky MDF: the status register is 1=ON, 0=OFF (said 0=ON, 1=OFF); removed the leftover "test" alarm at bit 6
- Arduino: new VscpFirmware Arduino library (`arduino/VscpFirmware`) that makes an Arduino a VSCP Level I node on a CAN bus, built on vscp-firmware-level2. `VscpNode` does nickname discovery, heartbeats, standard registers, register read/write, the decision matrix and saves the configuration (`VscpEepromStorage`); transports for the MCP2515 (`VscpCanMcp2515`, mcp_can library) and the ESP32 CAN controller (`VscpCanTwai`). Examples: MinimalNode, Blinky (follows the Blinky MDF), TemperatureSensor, Esp32Twai. Documentation in docs/vscp-arduino.md
- Arduino: `tests/arduino/run.sh` runs the library and the Blinky example against scripted CAN traffic on the PC; CI runs it and builds the examples with PlatformIO (Uno, Mega, ESP32). `tools/arduino-sync-library.sh` keeps the library's copies of the framework files in step with `src/` (`--check`, `--zip`)
- level2: the Level I "who is there" response read one byte before the GUID and one byte after the 32-byte MDF URL (found with the address sanitizer); the last byte of frame 6 is now always 0 as the specification says
- Fix the CANAL id helper declarations in vscp-firmware-helper.h: they were declared as `vscp_fwhlp__get...` (two underscores) but implemented as `vscp_fwhlp_get...`, so they could not be linked
- Fetch cJSON for the tests with CMake FetchContent instead of the third-party/cJSON submodule (same commit)
- level2: Level I compatibility fixes. Nickname probes now carry the probed nickname (they sent 0xff), the "all nicknames taken" check works, and a nickname won by probing is reported through `stdreg_change`
- level2: Level I decision matrix reads flags from row byte 1 (was byte 0, the originating address) and puts class bit 8 at 0x100
- level2: `vscp_frmw2_work()` runs the decision matrix and heartbeat/caps timers also when an event is passed in ACTIVE state
- level2: `vscp_frmw2_write_reg()` passes the selected page to `ops->write_reg` (was always 0); page select registers are writable
- level2: EXTENDED_PAGE_WRITE is only applied by the addressed node
- level2: the 100 us wait in extended page read no longer hangs when a 32-bit `get_timestamp()` wraps
- level2: standard registers user id, manufacturer id/sub id and device family/type read correctly (MSB first), Level II standard register addresses are handled, reserved ones read as zero
- helper: `vscp_fwhlp_getHeadFromCANALid` hard coded bit check no longer overflows a 16-bit int
- demos/blinky: blinky0.json is valid JSON again, its `files` section uses the object form the MDF parser reads, and the Level I heartbeat (CLASS1.INFORMATION) and Turn OFF (type 6) event codes are corrected; blinky0.mdf and blinky0.xml include the START/STOP (CLASS1.INFORMATION 25/24) correction from master
- demos/blinky: blinky0.mdf and blinky0.xml are regenerated from blinky0.json (the XML was from an older register layout); `tools/mdf-json2xml.py` does the conversion
- demos/blinky: module `level` in blinky0.json is 1 (Level I), not 0; the specification uses 1 and 2

## v26.11.4 - 2026-11-12

- Fixed invalid former reference (7f1d60c)
- Fix gtest source paths (3b5099e)
- Fix version bump header path (6cecdbe)
- Initial plan (6e3ca09)
- Fixed readme image (78327ba)
- Added images (ed5a51a)
- common folder renamed to src (0eaa9f5)
- Add TCP record layer with authenticated encryption to the binary protocol (790ac44)
- Allow starting the version update by hand (3616198)
- Add automatic library version year.month.patch (b7ed125)
- Add small footprint crypto switch for 8-bit targets (8327cfd)
- Add authenticated binary frames (AES-CBC + HMAC-SHA-256) (bdbd4d7)
- Decode CLASS2.MEASUREMENT_FLOAT MSB first and fix measurement bounds (1e5c6c2)
- tests: free parser allocated event data with free() (bdee7be)
- level2: fix out-of-bounds read and stack overflow in protocol events (52971f3)
- Clamp vscp_fwhlp_to_unix_ns() instead of overflowing (2391ea8)
- link: bound RETR line and free event on format error (0c4ffee)
- ws1/binary: require login, check AUTH sid, fix buffer overflows (fa320ce)
- Fix read past end of string in datestr parsers (3523f93)
- Bound and type check JSON event parsing (eb414c3)
- Updated shared files (94a4d13)
- Use PKCS#7 padding for AES frames (1e37de0)
- fixed logo path (a293933)
- Changed path to logo (97d4002)
- Fix VSCP_RS485_MAX_CLIENTS to 254 and update docs/tests accordingly (4995e8e)
- Initial plan (f1f8969)
- Add RS-485/RS-422 protocol support (1a86fe3)

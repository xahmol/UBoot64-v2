# UBoot64 v2 — Architecture and Technical Reference

Written in 2023 (v1), 2026 (v2) by Xander Mol
https://github.com/xahmol/UBoot64-v2

---

## Contents

1. [Project Overview](#1-project-overview)
2. [Build System](#2-build-system)
3. [Final Cartridge 3 Format](#3-final-cartridge-3-format)
4. [Memory Layout](#4-memory-layout)
5. [Banking Architecture](#5-banking-architecture)
6. [REU Usage](#6-reu-usage)
7. [Ultimate Command Interface (UCI)](#7-ultimate-command-interface-uci)
8. [Data Structures](#8-data-structures)
9. [Module Map and Function Reference](#9-module-map-and-function-reference)
10. [Startup Flow](#10-startup-flow)
11. [Key Design Considerations](#11-key-design-considerations)
12. [Oscar64 Compiler Quirks and Workarounds](#12-oscar64-compiler-quirks-and-workarounds)
13. [Porting from cc65 (v1) to Oscar64 (v2)](#13-porting-from-cc65-v1-to-oscar64-v2)

---

## 1. Project Overview
([Back to contents](#contents))

UBoot64 v2 is a boot menu cartridge for the Commodore 64 built around the Ultimate II+/U64 cartridge ecosystem. It presents an interactive menu of up to 18 configurable boot slots, each of which can launch a program file (via IEC or UCI), mount disk images on emulated drives, and preload a REU file — all without user intervention at boot time.

**Required hardware:**
- Commodore 64 (PAL or NTSC)
- Ultimate II+ or Ultimate 64 cartridge, firmware 3.4 or higher
- RAM Expansion Unit (REU), minimum 128 KB
- USB storage (up to 3 drives) or an SD card attached to the Ultimate device

**v2 vs v1:** v2 is a complete rewrite using the Oscar64 C/C++ cross-compiler for 6502, replacing the cc65 toolchain used in v1. The new compiler enables a single-pass compilation model, significantly better optimization, and native support for the FC3 multi-bank cartridge format without external linker scripts.

---

## 2. Build System
([Back to contents](#contents))

**Compiler:** Oscar64 — https://github.com/drmortalwombat/oscar64  
Expected at: `/home/xahmol/oscar64/bin/oscar64`

Oscar64 compiles a full program in one pass (no external linker). It supports C with many C++ extensions (namespaces, templates, lambdas, virtual functions). All source files are pulled in transitively via `#pragma compile("file.c")` directives in their corresponding headers.

**Build commands:**

```bash
make all      # Build uboot64.crt, uboot_upd12.prg, and distribution ZIP
make clean    # Remove build artifacts from build/
make deploy   # Deploy via FTP to Ultimate II+ (requires ULTHOST in Makefile)
```

**Outputs:**

| File | Description |
|------|-------------|
| `build/uboot64.crt` | Main bootable FC3-format cartridge image |
| `build/uboot_upd12.prg` | Standalone v1→v2 configuration upgrade utility |
| `uboot64_vX.Y.Z-YYYYMMDD-HHMM.zip` | Distribution ZIP with CRT, PRG, and README |

**Key compiler flags:**

| Flag | Purpose |
|------|---------|
| `-tm=c64` | Target Commodore 64 |
| `-tf=crt16` | 16 KB cartridge ROM format |
| `-cid=3` | Cartridge ID 3 = Final Cartridge 3 compatible |
| `-csub=1` | Cartridge sub-type 1 |
| `-cname=uboot64` | Cartridge name string embedded in ROM header |
| `-O2` | Optimization level 2 |
| `-dNOFLOAT` | Exclude float support from printf/stdlib |
| `-dHEAPCHECK` | Enable heap integrity checking (debug aid) |
| `-dVERSION="..."` | Version string injected at compile time |
| `-i=include` | Additional include search path |
| `-n` | Suppress non-error output |
| `-g` | Debug symbols (`.asm`, `.map`, `.lbl`, `.int` outputs) |

**Version scheme:** `vMAJOR.MINOR.PATCH-YYYYMMDD-HHMM`, e.g. `v2.0.0-20260428-1800`

**Oscar64 6502 constraints:**
- Prefer `unsigned` arithmetic — signed operations require more cycles on 6502
- Prefer `char`/`unsigned char` over wider integer types wherever possible
- Avoid recursion and function pointers — they disable static call graph analysis, preventing register and zero-page variable optimization
- Float operations are costly; `-dNOFLOAT` removes them from standard library
- The CPU hardware stack is only 256 bytes; Oscar64 uses a separate software data stack in RAM for C function call frames

**Debug artifacts:**  
`build/*.asm`, `*.map`, `*.lbl`, `*.int` are generated alongside the binary and are useful for tracing 6502 addresses back to C source lines.

---

## 3. Final Cartridge 3 Format
([Back to contents](#contents))

### Overview

The Final Cartridge 3 (FC3) is a 64 KB ROM cartridge for the Commodore 64, organized as 4 banks of 16 KB each. It uses a non-standard banking scheme with the ROM visible at `$8000–$BFFF` (ROML at `$8000–$9FFF`, ROMH at `$A000–$BFFF`).

### Bank Switching

Bank switching is performed by writing to the memory-mapped register at `$DFFF`. The lower 2 bits select the active bank (0–3). This is the `FC3` macro in `include/fc3.h`:

```c
#define FC3 (*(volatile char *)0xdfff)
```

Writing to `$DFFF` selects which 16 KB bank appears at `$8000–$BFFF`.

### ROM Header

The CRT file format embeds a standard cartridge header. Oscar64 generates this header from the `-tf=crt16`, `-cid=3`, `-csub=1`, and `-cname=uboot64` flags. The CRT format places:
- `EXROM = 1, GAME = 1` — cartridge is visible; the 16 KB ROM bank appears at `$8000–$BFFF`

### Cross-Bank Calls

Because code in different banks cannot call each other directly (only one bank is visible at a time), Oscar64's `fc3.c`/`fc3.h` provide a small trampoline that lives in RAM (copied from bank 0 at boot):

```c
void fc3_call(char bank, void (*func)());
```

This saves the current bank, switches to the target bank, calls the function, then restores the original bank. A variant `fc3_callr` passes a return value back.

The banking control code (`fc3control` section, `$8200–$8300` in ROM, mapped to `$C000` in RAM) is copied to `$C000` at startup and stays resident throughout the session.

### Cartridge Boot Sequence

At power-on or reset the C64 ROM detects the cartridge by checking `$8004–$8008` for the magic bytes `CBM80`. The FC3 ROM at bank 0 provides these bytes in the standard cartridge header. Control then passes to the cold start vector at `$8000` (the `start` region, `$8060–$8200` in ROM).

---

## 4. Memory Layout
([Back to contents](#contents))

### RAM ($0000–$7FFF and $8000–$BFFF when banking active)

| Address range | Size | Contents |
|--------------|------|----------|
| `$0000–$00FF` | 256 B | Zero page — used by C64 KERNAL and Oscar64 variables/registers |
| `$0100–$01FF` | 256 B | CPU hardware stack |
| `$0200–$02FF` | 256 B | C64 KERNAL workspace |
| `$0300–$033F` | 64 B | KERNAL indirect vectors |
| `$0340–$037F` | 64 B | Cassette buffer — repurposed for sprite data (`SpriteData`) |
| `$0380–$08FF` | ~1.5 KB | Available RAM (KERNAL workspace tail) |
| `$0900–$7FFF` | ~28.5 KB | **Bank 0 common routines** (copied from ROM at boot) + BSS/heap/stack |
| `$0400–$07E7` | 1000 B | Screen RAM (40×25 characters) |
| `$D800–$DBE7` | 1000 B | Colour RAM (40×25 colour nybbles, I/O region) |

### Oscar64 RAM Regions

Defined in `src/main.c` via `#pragma region`:

| Region | RAM address | ROM source | Contents |
|--------|------------|------------|----------|
| `main` | `$4900–$7FFF` | — | BSS, heap, stack (Oscar64 runtime) |
| `start` | `$8060–$8200` | Bank 0 ROM | FC3 cold-start entry, startup message, sprite data |
| `fc3control` | `$8200–$8300` → `$C000` | Bank 0 ROM | Banking trampoline, `fc3_call` implementation |
| `bank0` | `$8300–$C000` → `$0900` | Bank 0 ROM | Common code+data: core.c, fileio.c, petscii_ascii.c, main.c (mainloop) |

**Note:** The `→` notation means the code is stored in ROM at the left address but copied to RAM and executed from the right address.

### ROM Banks ($8000–$BFFF, 16 KB each)

| Bank | ROM address | Contents |
|------|------------|----------|
| 0 | `$8000–$BFFF` | Cold start, banking control, common routines (bank0 region) |
| 1 | `$8000–$BFFF` | Slot menu UI, NTP/config, colour editor |
| 2 | `$8000–$BFFF` | File browser, directory listing engine |
| 3 | `$8000–$BFFF` | Conversion of old files, programs from UCI mode, splash screen |

### Global Variables in RAM (bank 0 / `$0900` region)

All program global variables are declared in `src/main.c` and reside in the bank 0 data section (copied to `$0900+` at boot). Key globals:

| Variable | Type | Purpose |
|----------|------|---------|
| `path[8][MAXFILENAME]` | char[8][51] | Directory trace path segments |
| `pathfile[MAXFILENAME]` | char[51] | Selected filename |
| `pathdevice` | char | IEC device number of selected file |
| `pathrunboot` | char | Run/boot flags for selected file |
| `depth` | char | Current directory trace depth |
| `trace` | char | Directory trace active flag |
| `comma1` | char | ,1 load flag |
| `demomode` | char | Demo mode flag |
| `reuflag` | char | REU file selection flag |
| `addmountflag` | char | Add-mount-image flag (1=drive A, 2=drive B) |
| `runmountflag` | char | Run-from-mount flag |
| `mountflag` | char | Mountable image detected flag (1=disk, 2=REU) |
| `reudetected` | int | Detected REU size in 64 KB units |
| `Slot` | SlotStruct | Active slot data (working buffer) |
| `BufferSlot` | SlotStruct | Slot copy buffer for reorder operations |
| `cfg` | ConfigStruct | Global configuration |
| `imagename` | char[51] | REU image filename |
| `imageaname/imageapath` | char[] | Drive A disk image name and path |
| `imagebname/imagebpath` | char[] | Drive B disk image name and path |
| `imageaid/imagebid` | char | IEC IDs for drives A and B |
| `execute_commands[200]` | char[] | BASIC commands to stuff into keyboard buffer on exit |
| `execute_keys[10]` | char[] | Enter keypresses to stuff into keyboard buffer |
| `cw` | CharWin | Main screen character window (Oscar64 windowing) |

---

## 5. Banking Architecture
([Back to contents](#contents))

### Section Directives

Oscar64 uses `#pragma code(section)` and `#pragma data(section)` to direct subsequent code and data into named sections. Sections are grouped into regions with specific ROM bank numbers and optional RAM relocation targets.

```c
// Bank 0 — common routines, runs from RAM at $0900
#pragma code(code)
#pragma data(data)

// Bank 1 — slot menu UI
#pragma code(bcode1)
#pragma data(bdata1)

// Bank 2 — file browser
#pragma code(bcode2)
#pragma data(bdata2)
```

Every source file declares its bank at the top with these pragmas. The compiler ensures all code and data for that file are linked into the correct ROM bank.

### Cross-Bank Call Mechanism

```c
// Switch to bank 1 and call mainmenu()
fc3_call(1, mainmenu);

// Switch to bank 2 and call mainLoopBrowse()
fc3_call(2, mainLoopBrowse);
```

`fc3_call` is in the `fc3control` section, which resides at `$C000` in RAM throughout the session. It:
1. Writes the target bank number to `$DFFF`
2. Performs a JSR to the function address (valid in the target bank's ROM space)
3. Does **not** restore the previous bank on return: the called bank stays mapped at `$8000–$BFFF` until the next `fc3_call()`. (Earlier versions of this document said it restores the bank; the code never did.) Code that depends on a particular bank being mapped must select it itself.

Bank 0 code runs from RAM (`$0900+`) and is always accessible regardless of which ROM bank is selected, so no `fc3_call` wrapper is needed for cross-module calls within bank 0.

### Which Bank Calls Which

| Caller bank | Called function | Target bank | Mechanism |
|-------------|----------------|-------------|-----------|
| Bank 0 (mainloop) | `mainmenu()` | Bank 1 | `fc3_call(1, mainmenu)` |
| Bank 0 (mainloop) | `runbootfrommenu()` | Bank 1 | direct (runs from RAM) |
| Bank 0 (mainloop) | `mainLoopBrowse()` | Bank 2 | `fc3_call(2, mainLoopBrowse)` |
| Bank 0 (mainloop) | `pickmenuslot()` | Bank 1 | `fc3_call(1, pickmenuslot)` |
| Bank 0 (mainloop) | `information()` | Bank 1 | `fc3_call(1, information)` |
| Bank 0 (mainloop) | `editmenuoptions()` | Bank 1 | `fc3_call(1, editmenuoptions)` |
| Bank 0 (mainloop) | `edittimeconfig()` | Bank 1 | `fc3_call(1, edittimeconfig)` |
| Bank 1 (slotmenu) | `show_splash_screen()` | Bank 3 | `fc3_callret(3, show_splash_screen, 1)` |
| Bank 0 (mainloop) | `readconfigfile()`, `read_slotsfile_verbose()` | Bank 3 | `fc3_call(3, f)` |
| Bank 1 (slotmenu, time) | `write_slotsfile()`, `read_slotsfile()`, `writeconfigfile()` | Bank 3 | `fc3_callret(3, f, 1)` |
| Bank 1 (slotmenu) | `get/save_slot_to_reu()` | Bank 0 | direct (bank 0 runs from RAM) |
| Bank 2 (filebrowse) | `pathconcat()` | Bank 0 | direct (bank 0 runs from RAM) |
| Bank 2 (filebrowse) | `errorexit()` | Bank 0 | direct (bank 0 runs from RAM) |

---

## 6. REU Usage
([Back to contents](#contents))

### Hardware

The RAM Expansion Unit (REU) provides additional memory beyond the C64's 64 KB address space. It is accessed via DMA registers at `$DF00–$DF0A`. Oscar64 provides `reu_load()` and `reu_store()` for transparent DMA transfers between main RAM and REU memory.

The minimum required REU size is 128 KB (2 × 64 KB). The `reudetected` global stores the detected size in 64 KB units (e.g. `reudetected = 2` for 128 KB, `reudetected = 16` for 1 MB).

### REU Address Map

REU memory is divided into two logical zones:

| Zone | REU address range | Size | Contents |
|------|--------------------|------|----------|
| Slot data | `0` – `SLOTS × sizeof(SlotStruct) - 1` | 29,088 bytes | 18 boot slot records |
| Directory listing | `SLOTS × sizeof(SlotStruct)` onwards | Remaining REU | REU-backed doubly-linked list of directory entries |

`SLOT_REU_START = 0` is the base address. `sizeof(SlotStruct)` = 1616 bytes (format v4), so 18 slots occupy 29,088 bytes at the start of REU.

### Slot Data in REU

Each of the 18 `SlotStruct` records is stored sequentially in REU starting at address 0. Access functions in `src/fileio.c`:

- `get_slot_from_reu(n)` — DMA loads slot `n` from REU into the `Slot` global
- `save_slot_to_reu(n)` — DMA stores the `Slot` global into slot `n` in REU

The address formula: `address = n × sizeof(SlotStruct) + SLOT_REU_START`

### Directory Listing in REU

`src/filebrowse.c` uses REU as a heap for a doubly-linked list of `DirElement` records. The list starts after the slot data at address `SLOT_REU_START + SLOTS × sizeof(Slot)`.

Each `DirElement` consists of a `DirMeta` header (16 bytes) followed by the filename string. The `next` and `prev` fields in `DirMeta` are raw REU byte addresses, used as 32-bit pointers within REU space.

Navigation is by DMA: `dir_get_element(address)` loads the element at a given REU address into the `presentdirelement` global, which is then used for display or comparison.

The maximum REU address is tracked to avoid overflow:
```c
unsigned long maxreuaddress = (reudetected * 65536) - 1;
```

### Slot File Persistence

Slot and config data are persisted as binary files via UCI, at the root of
whichever storage device `resolve_storage_path()` (`src/fileio.c`) resolves
to:
- **Config file:** `<device>/dmbcfg.cfg` — serialized `ConfigStruct`
- **Slots file:** `<device>/dmbslt.cfg` — serialized 18 × `SlotStruct`

**Device resolution:** `resolve_storage_path()` gets the storage devices
present from one listing of the UCI root directory, `uii_scan_media()` from
the UCI library (every directory whose name starts with "sd" or "usb", as
lower case ASCII paths such as `/sd/`, `/usb0/`). It tries the SD card
first, then the USB devices in listing order. For each device it
`uii_change_dir()`s in and tries to open the config file: the first device
where the file actually exists wins (`configpath` is set to it, return
value `2`). If no device has an existing config, the first device present
is used instead, so a fresh install creates files there (return value `1`).
Return value `0` means no device was found at all. `configpath` holds ASCII,
so it is converted to PETSCII (`asc2pet_path()`) before it is shown. Until
v4.0.0 the function tried the fixed list `storagepaths[]` (`/sd/`, `/usb0/`,
`/usb1/`, `/usb2/`) with one `uii_change_dir()` each; `storagepaths[]` is
still used by the USB reroute in `mountimage()` and
`load_reu_with_reroute()`.
`mainloop()` (`src/main.c`) retries the whole scan for up to 5 seconds
before giving up (USB/SD enumeration may still be in progress at cold boot),
matching the retry pattern already used for UCI/REU detection earlier in
the same function.

`read_slotsfile()`, `write_slotsfile()`, and `readconfigfile()` themselves
are unchanged — they always `uii_change_dir(configpath)` before their own
I/O, so once `configpath` is resolved at startup they transparently operate
on whichever device was found. The upgrade tools (`src/uboot_upd12.c`,
`src/uboot_upd23.c`) carry their own copy of `resolve_storage_path()`,
since they're compiled independently — it must
resolve to the same device the main cartridge will use, or an upgrade could
land on a device the cartridge never looks at.

**Safe replacement (2026-12-28).** The config and slot file functions are in bank 3, because bank 0 is full.
- A save writes a new file (`dmbcfg.new`, `dmbslt.new`), reads its size back and only then deletes the old file and renames the new one (`replace_file()`). The size check is needed: the firmware's write command ignores a short write, so a full disk answers "00,OK" too.
- After an interruption between the delete and the rename, the next start finds no old file and renames the `.new` file (`resolve_storage_path()`, `load_slots()`).
- Defaults are written only when the firmware says `FILE DOESN'T EXIST` (`FILE_MISSING`). Any other error ends in a message; the user's file stays.
- A slot file that ends too early is reported, instead of being read for ever. `Slot.cfgvs` 0, which v4.0.0 left in deleted slots, is set to `CFGVERSION` when the file is read.
- A slot whose REU image was loaded but whose program can't be started: the image lies over the slots in the REU, so `runbootfrommenu()` reads the slot file again.

Because the UCI data queue is limited to 512 bytes per transfer, large structures are written in `SAVE_BUF_SIZE` (500 byte) chunks in `write_slotsfile()`, draining via `uii_write_file()` in a loop.

---

## 7. Ultimate Command Interface (UCI)
([Back to contents](#contents))

The UCI is the hardware interface exposed by the Ultimate II+/U64 cartridge at memory-mapped I/O registers `$DF1C–$DF1F`. All file, network, and control operations go through it.

**Source:** firmware lives in [GideonZ/1541ultimate](https://github.com/GideonZ/1541ultimate). The C library is [ultimate-uci-oscar64](https://github.com/xahmol/ultimate-uci-oscar64), included as a git submodule in `lib/ultimate-uci-oscar64` (pinned to a release tag: v1.2.0 since 2026-10-02, v1.2.1 since 2026-10-03 (`uii_load_config` fix), v1.3.0 since 2026-10-03, v1.4.0 since 2026-10-03 (adds only the Heartbeat player, unused here: the cartridge code is unchanged)), originally adapted from [xlar54/ultimateii-dos-lib](https://github.com/xlar54/ultimateii-dos-lib). Its manual is `lib/ultimate-uci-oscar64/docs/UCILIB_MANUAL.md`. Fixes go to that repository, never into the submodule. All of it compiles into the bank 0 `code`/`data` sections; until v1.2.0 UBoot64's own copy put `uii_set_time()`/`uii_udpconnect()` in bank 1 and `uii_open_dir()`/`uii_get_dir()` in bank 2, which a submodule can't do. Bank 0 had room for them (about $400 bytes still free afterwards). With v1.3.0 (larger protocol engine) bank 0 was exactly full, so the cartridge build uses the library's section hook (`-dUII_NETWORK_CODE=bcode1 -dUII_NETWORK_DATA=bdata1` in the Makefile) to put the network module into bank 1, where its only user, the NTP code in `src/time.c`, lives: $1A2 bytes free in bank 0 afterwards (2026-10-03).

**Coverage (2026-09-25):** the library now wraps every command of released firmware 3.15a that works on an Ultimate II+ except the new HTTP target (deferred), including the SoftIEC target functions in `ultimate_softiec_lib.c/h`. UBoot64 itself uses only the subset below; Oscar64 drops the uncalled functions, so bank usage is unchanged. See `lib/ultimate-uci-oscar64/docs/UCILIB_MANUAL.md` §17 for the full command coverage table.

### Registers

| Register | Address | Direction | Purpose |
|----------|---------|-----------|---------|
| `status` | `$DF1C` | Read | Status/state bits (busy, error, data-available) |
| `id` | `$DF1D` | Read | Identity — `$C9` confirms UCI present |
| `respdata` | `$DF1E` | Read | Response data FIFO byte |
| `statusdata` | `$DF1F` | Read | Status string FIFO byte |
| `control` | `$DF1C` | Write | Control bits: push command, acknowledge, abort, clear |
| `cmddata` | `$DF1D` | Write | Command data byte to send |

**Detection:** `uii_detect()` checks `id == 0xC9`.

### Targets

| ID | Constant | Use |
|----|----------|-----|
| `0x01` | `TARGET_DOS1` | Drive A file/directory operations |
| `0x02` | `TARGET_DOS2` | Drive B file/directory operations |
| `0x03` | `TARGET_NETWORK` | TCP/UDP sockets |
| `0x04` | `TARGET_CONTROL` | Drive power, disk mount/unmount, device info |
| `0x05` | `TARGET_SOFTIEC` | SoftIEC partition management (firmware 3.15+) |

### Protocol Flow

Every UCI operation follows this pattern:

```c
uii_sendcommand(cmd, len);  // write target + opcode + args to $DF1D, then PUSH_CMD
uii_readdata();             // drain response data into uii_data[]
uii_readstatus();           // drain status string into uii_status[]
uii_accept();               // send ACK to release UCI
```

Success check: `UII_SUCCESS` — true when `uii_status[0]=='0' && uii_status[1]=='0'`.

**Queue limits:** data queue 512 bytes (`DATA_QUEUE_SZ`), status queue 256 bytes (`STATUS_QUEUE_SZ`). This is why `fileio.c` chunks large file transfers.

### Key UCI Functions Used

| Function | Target | Purpose |
|----------|--------|---------|
| `uii_detect()` | — | Check if UCI hardware is present |
| `uii_open_file(attrib, name)` | DOS1 | Open file (0x01=read, 0x06=write) |
| `uii_close_file()` | DOS1 | Close currently open file |
| `uii_read_file(len)` | DOS1 | Request up to `len` bytes from open file |
| `uii_write_file(data, len)` | DOS1 | Write up to 500 bytes to open file |
| `uii_delete_file(name)` | DOS1 | Delete named file |
| `uii_open_dir()` | DOS1 | Open current directory for streaming |
| `uii_get_dir()` | DOS1 | Stream directory entries |
| `uii_change_dir(path)` | DOS1 | Navigate to directory |
| `uii_change_dir_home()` | DOS1 | Navigate to USB root |
| `uii_get_path()` | DOS1 | Read current path into `uii_data` |
| `uii_load_reu(size)` | DOS1 | Load REU image from open file |
| `uii_save_reu(size)` | DOS1 | Save REU image to open file |
| `uii_mount_disk(id, name)` | CONTROL | Mount disk image on IEC drive |
| `uii_unmount_disk(id)` | CONTROL | Unmount disk image from IEC drive |
| `uii_parse_deviceinfo()` | CONTROL | Detect connected drives, populate `uii_devinfo[]` |
| `uii_enable_drive_a/b()` | CONTROL | Power on emulated drive A/B |
| `uii_disable_drive_a/b()` | CONTROL | Power off emulated drive A/B |
| `uii_get_time()` | TIME | Read RTC time into `uii_data` |
| `uii_set_time(str)` | TIME | Set RTC time from formatted string |
| `uii_udpconnect(host, port)` | NETWORK | Open UDP socket for NTP (NTP is UDP-based, not TCP) |
| `uii_enable()` / `uii_wait_for_uci(timeout)` | — | Firmware 3.15+: write the UCI unlock sequence ($AB→$D038, $CD→$D036) so UCI auto-enables without the user turning it on in the Ultimate menu first, then poll `uii_detect()` |
| `uii_add_partition(index, name, path)` | SOFTIEC | Add (or idempotently re-point) a SoftIEC partition (firmware 3.15+); see §9's `filebrowse.c` section for how the browser uses this. No `uii_del_partition()` wrapper is provided even though `SOFTIEC_CMD_DEL_PARTITION` exists in the protocol -- confirmed on real hardware, even from a clean power-cycle, that it does not actually remove the partition from the live table; see the "not persistent" note below for why that's fine to live without |

---

## 8. Data Structures
([Back to contents](#contents))

All fixed-size structures — no dynamic allocation. Maximum 18 slots, 256-char paths, 51-char filenames.

### `SlotStruct` — one boot slot (`include/defines.h`)

1616 bytes per slot (format v4; 1360 in v2/v3), 18 slots total, stored in REU.

| Field | Type | Size | Purpose |
|-------|------|------|---------|
| `cfgvs` | char | 1 | Config version stamp — must equal `CFGVERSION` (0x04 since v4.0.0) |
| `path` | char[256] | 256 | USB directory path for the boot file |
| `menu` | char[31] | 31 | Display name in the boot menu |
| `file` | char[51] | 51 | Boot filename |
| `cmd` | char[81] | 81 | Optional BASIC command to execute before boot |
| `reu_image` | char[51] | 51 | REU image filename to preload |
| `reu_path` | char[256] | 256 | USB path to the REU image. Stored since v4.0.0; before that the REU was loaded from `image_a_path`. Slots with an empty `reu_path` fall back to `image_a_path` at boot and are written back with the path filled in; `uboot_upd12`/`uboot_upd23` fill it during migration |
| `reusize` | char | 1 | REU size index (0–7, maps into `reusizelist`) |
| `runboot` | char | 1 | Bitmask of `EXEC_*` flags for boot mode |
| `device` | char | 1 | IEC device ID for boot (8–30) |
| `command` | char | 1 | Bitmask: `COMMAND_CMD`/`COMMAND_REU`/`COMMAND_IMGA`/`COMMAND_IMGB` |
| `image_a_path` | char[256] | 256 | USB path to drive A disk image |
| `image_a_file` | char[51] | 51 | Drive A disk image filename |
| `image_a_id` | char | 1 | IEC device ID for drive A image |
| `image_b_path` | char[256] | 256 | USB path to drive B disk image |
| `image_b_file` | char[51] | 51 | Drive B disk image filename |
| `image_b_id` | char | 1 | IEC device ID for drive B image |
| `isdefault` | char | 1 | 1 = this slot auto-boots after the configured timeout; compared strictly `== 1` since legacy slot files hold filler byte `'u'` (117) here |
| `partition` | char | 1 | SoftIEC partition number to select (via `iec_select_partition()`) before boot, firmware 3.15+; 0 = don't send a partition-select command — the pre-3.15 behavior, which is also what every slot saved before this field existed reads back as. If this equals `RESERVED_ROOT_PARTITION` (254), `slotmenu.c`'s boot path calls `uii_add_partition(RESERVED_ROOT_PARTITION, UBOOT_PARTITION_NAME, "/")` again first (idempotent, see the "not persistent" note below) before selecting it, since a slot can boot straight from a fresh power-on with no prior `CH_F3` IEC-mode entry to have provisioned it that session. Any other nonzero value is a user-configured partition, assumed to already exist by whatever created it — UBoot64 never provisions those |
| `settings` | char[256] | 256 | Format v4 (offset 1349): full Ultimate path (ASCII) of the slot's own settings file, chosen with **S** in the file browser (GitHub #22); empty = automatic `<image or program>.cfg` lookup |
| `padding` | char[11] | 11 | Reserved; pads struct size to multiple of 16 (1616) |

**Why `partition` needed a version bump, not just a byte carved out of `padding`:**
repurposing one byte of the (formerly 12-byte) padding for `partition` looked
size-neutral, but `fileio.c`'s default-slot-creation code stamps a literal
watermark string (`"uboot64 x mol"`) across the *entire* padding array, not
zeros — every existing v2 slot had `'u'` (117) in what is now `partition`,
not 0. Fixed by bumping `CFGVERSION` 2→3 and shipping `uboot_upd23.prg`
(`src/uboot_upd23.c`), which sanitizes `partition=0` and bumps `cfgvs` for
every slot. Lesson: never assume a struct's "reserved/padding" bytes are
actually zero in existing saved data — check what the current code writes
there before repurposing any of it, even when a field is explicitly
documented as unused.

**Command flags (`command` field bitmask):**

| Flag | Value | Meaning |
|------|-------|---------|
| `COMMAND_CMD` | 0x01 | Execute user-defined BASIC command before boot |
| `COMMAND_REU` | 0x02 | Preload REU image |
| `COMMAND_IMGA` | 0x04 | Mount drive A disk image |
| `COMMAND_IMGB` | 0x08 | Mount drive B disk image |

**Execute flags (`runboot` field bitmask):**

| Flag | Value | Meaning |
|------|-------|---------|
| `EXEC_MOUNT` | 0x01 | Run from mounted disk (not IEC filesystem) |
| `EXEC_COMMA1` | 0x02 | Load with `,1` (absolute load) |
| `EXEC_DEMO` | 0x10 | Demo mode (power down non-essential drives) |

**Mount/command-only slots:** `Slot.file` may be empty. `execute()` (`src/core.c`)
skips the `load`/`run` keystroke injection when `prg` is empty, running only the
optional `Slot.cmd` (if any) and landing in BASIC `READY.` — used for slots that
only mount a disk and/or run a command, with no program launch.

**USB port auto-reroute:** `image_a_path`/`image_b_path` embed a literal
`/usb0/`, `/usb1/`, `/usb2/`, `/usb*/`, or `/sd/` prefix, set once at
slot-edit time — `/usb*/` is the Ultimate firmware's own wildcard alias
for "whichever single USB stick is present" (returned verbatim by
`uii_get_path()` when only one stick is connected at edit time; a real
numbered port only appears when multiple sticks are connected
simultaneously, disambiguating which one is meant). If the stick has since
moved to a different USB port, `mountimage()` and `load_reu_with_reroute()`
(`src/slotmenu.c`, `src/fileio.c`) detect the stale path and retry the
same sub-path on the numbered USB ports by swapping the (fixed-length)
6-byte prefix in place — recognized structurally as `"/usb" + one char +
"/"`, so this covers both literal `/usb0|1|2/` ports and the `/usb*/`
wildcard (which never matches a specific port number, so none gets
excluded and all three are tried). This mutates only the in-memory `Slot`
copy loaded by `get_slot_from_reu()`; nothing in the boot path calls
`save_slot_to_reu()`, so the change is scoped to that one boot and the
persisted slot still points at its originally configured port. `/sd/`
paths are excluded from the search (there is only one SD slot, no
alternate port to try) but still fail through to the same "insert stick"
message on `errorexit()`. `Slot.path`/`Slot.device` (the non-mount boot
path, addressed by IEC device number via `cmd()`) is out of scope — it
never contains a USB-port-prefixed path (see `pathconcat()`, `src/core.c`).

The retry loop drives the *real* operation directly
(`uii_mount_disk()`/`uii_open_file()`) rather than a separate existence
probe — two dedicated-probe attempts (`uii_open_file()` misused as a
read-open check, then `uii_file_stat()`) were tried and both broke real
disk-image mounts on hardware: the firmware special-cases disk images
across multiple generic file-query commands in ways that don't align with
simple existence checks (`uii_open_file()` → documented
`"89,NOT A DISK IMAGE"`; `uii_file_stat()` → undocumented `"92"`, see
`lib/ultimate-uci-oscar64/docs/UCILIB_MANUAL.md`). Since the real operation is side-effect-free on
failure (nothing mounts/opens unless the right file was actually found),
using it as its own probe is both simpler and reliable. For
`mountimage()`, `uii_mount_disk()`'s own status distinguishes a port
problem from a real one: `"82,FILE NOT FOUND"` (undocumented, confirmed on
hardware) means keep hunting other ports; anything else (`"89,NOT A DISK
IMAGE"`, `"90,DRIVE NOT PRESENT"`) is a genuine, non-port problem that
trying other ports can't fix, so it's surfaced immediately via
`ErrorCheckMmounting()` instead of looping through ports with a misleading
"insert stick" prompt. `load_reu_with_reroute()` needs no such distinction
— `.REU` files aren't disk-image-type-checked, so any `uii_open_file()`
failure there is treated uniformly as "keep hunting."

### `ConfigStruct` — global preferences (`include/defines.h`)

| Field | Type | Purpose |
|-------|------|---------|
| `version` | char | Config file version — must equal `CFGVERSION` (0x04 since v4.0.0; older versions are converted at start-up) |
| `timeon` | char | NTP sync enabled: 0=off, 1=on |
| `host` | char[81] | First NTP server hostname |
| `secondsfromutc` | long | UTC offset in seconds (e.g. 3600 = UTC+1) |
| `verbose` | char | Start-up feedback: `VERBOSE_SILENT` 0 (spinner), `VERBOSE_ON` 1 (messages), `VERBOSE_WAIT` 2 (messages, then wait for a key); as in DMBoot v5 |
| `colors` | ColorPalette | Embedded UI colour palette |
| `timeoutidx` | char | Index into `timeoutlist[]`/`timeoutseconds[]` (`src/main.c`); 0 = auto-boot timeout off |
| `iec_root_partition` | char | Firmware 3.15+: 0=off (default), 1=auto-create/select `RESERVED_ROOT_PARTITION` (254, root path `/`) whenever entering IEC mode on a SoftIEC device, so browsing sees the whole filesystem without the user having to configure a partition themselves first. Never overwrites a partition the user already configured at that index (see `src/filebrowse.c`'s `CH_F3` conflict check). Toggled via **F8** in `edittimeconfig()`; appended at the end of `ConfigStruct`, so old config files (shorter than `sizeof(cfg)`) load with this `== 0`, same zero-fill mechanism as `timeoutidx` above — no version bump needed for this field specifically |
| `host2`, `host3` | char[81] each | Second and third NTP server (v4.0.0, appended). `get_ntp_time()` tries `host`, `host2`, `host3` in order, skipping empty ones, until one answers (as in DMBoot v5). Old config files keep the defaults set in `mainloop()` (`time.windows.com`, `pool.ntp.org`) |

**Auto-boot timeout:** when `cfg.timeoutidx != 0` and one slot has
`isdefault == 1`, `mainmenu()` (`src/slotmenu.c`) calls `autobootcountdown()`
*before* drawing the normal menu. `autobootcountdown()` shows a standalone
countdown screen (default slot name + remaining seconds) and polls with
`cwin_checkch()` (non-blocking key check) against the CIA1 TOD seconds
register (`cia1.tods`, BCD, converted via `bcdtoseconds()`). **Any** keypress
cancels the countdown and is discarded — it is never treated as a selection,
so the user always lands in the normal menu to make their real choice; only
the countdown reaching zero with no keypress boots anything. On timeout,
`autobootcountdown()` calls `runbootfrommenu(defaultslot)` directly and
returns 1, which makes `mainmenu()` return immediately without drawing the
menu (the call never returns in practice, since `runbootfrommenu()` always
ends in `execute()`'s unconditional `fc3_exit()`). This bypasses
`menuselect`/`main.c`'s key-based dispatch entirely — synthesizing a fake
keypress via `menuslotkey(defaultslot)` was tried first, but `menuslotkey()`
returns lowercase ASCII for slots 10-17 (`'a'`-`'h'`) while
`main.c`'s dispatch loop and `keytomenuslot()` only recognize uppercase
(what a real keypress actually sends), so a default slot at position 10+
went unrecognized by every dispatch branch and the menu re-entered the
countdown forever — confirmed on hardware, fixed by calling
`runbootfrommenu()` directly instead of round-tripping through a key.

`cfg.timeoutidx` is set via **F4** in `edittimeconfig()` (`src/time.c`); the
default slot is set/cleared via **F6** (`toggledefaultslot()`) in
`editmenuoptions()` (`src/slotmenu.c`). Config files written before this
field existed are shorter than `sizeof(cfg)`; `readconfigfile()`
(`src/fileio.c`) copies only the bytes actually read (`uii_readdata()`'s
return count) over the defaults `mainloop()` set just before, so old files
load with `timeoutidx == 0` (off) with no version bump or upgrade tool
required. (Until v4.0.0 it zeroed `cfg` first; since then the tail fields
keep their defaults, which the NTP servers 2 and 3 need.)

### `ColorPalette` — UI colour scheme (nested in `ConfigStruct`)

| Field | UI element |
|-------|-----------|
| `background` | Screen background |
| `border` | Screen border |
| `header1` | Primary header row |
| `header2` | Secondary header row |
| `text` | Normal body text |
| `text_input` | User input fields |
| `key` | Key/shortcut highlights |
| `diritem_normal` | Directory entry (unselected) |
| `diritem_select` | Directory entry (highlighted) |
| `error` | Error messages |
| `ok` | Success/confirmation messages |

### `DirMeta` / `DirElement` / `Directory` (`src/filebrowse.c`)

These structures are local to `filebrowse.c`. `next`/`prev` fields are raw REU byte addresses (32-bit), not CPU pointers.

**`DirMeta`** — metadata node (16 bytes):

| Field | Purpose |
|-------|---------|
| `next` | REU address of next entry (0 = end of list) |
| `prev` | REU address of previous entry (0 = start) |
| `type` | Entry type: `CBM_T_PRG`, `CBM_T_DIR`, `CBM_T_FREE`, etc. |
| `length` | Filename length in bytes (including null) |
| `select` | Selection flag: 0=unselected, 1=selected |
| `size` | Size in 256-byte blocks (IEC only), `unsigned` (16 bit; a `char` before v4.0.0 showed sizes modulo 256). For a partition-list entry: the partition number |
| `access` | Access flags: `CBM_A_RO`=1 (locked file, `<` after the type), `CBM_A_RW`=3 |
| `stub[4]` | Reserved (one byte went to `size`, so the record stays 16 bytes) |

**`DirElement`** — one directory entry:

| Field | Purpose |
|-------|---------|
| `name[51]` | Entry name (ASCII for UCI, PETSCII for IEC) |
| `meta` | Embedded `DirMeta` |

**`Directory`** — active pane state:

| Field | Purpose |
|-------|---------|
| `firstelement` | REU address of list head |
| `firstprint` | REU address of first visible entry (scroll position) |
| `lastprint` | REU address of last visible entry on screen |
| `present` | REU address of currently highlighted entry |
| `drive` | Drive number (0=A, 1=B) |
| `position` | Cursor row (0–18) |
| `path[256]` | Current directory path string |
| `free` | Free blocks on device (IEC only) |
| `address` | Next available REU write address |

### UCI Hardware Structs (`lib/ultimate-uci-oscar64/include/ultimate_common_lib.h`)

**`UII_READ`** — read registers at `$DF1C`:

| Field | Offset | Purpose |
|-------|--------|---------|
| `status` | +0 | Status bits (busy, error, data-available) |
| `id` | +1 | Identity byte — `0xC9` = UCI present |
| `respdata` | +2 | Response data FIFO byte |
| `statusdata` | +3 | Status string FIFO byte |

**`UII_WRITE`** — write registers at `$DF1C`:

| Field | Offset | Purpose |
|-------|--------|---------|
| `control` | +0 | Control bits: push, acknowledge, abort, clear |
| `cmddata` | +1 | Command byte to send |

**`DevInfo`** — drive state (array `uii_devinfo[4]`, indexed by target ID − 1):

| Field | Purpose |
|-------|---------|
| `exist` | 0=absent, 1=present |
| `type` | Drive type code |
| `power` | Power state |
| `id` | IEC device ID |

---

## 9. Module Map and Function Reference
([Back to contents](#contents))

### Bank 0 — Common routines (run from RAM at `$0900+`)

#### `src/main.c` — Entry point, global variables, main event loop

| Function | Description |
|----------|-------------|
| `int main(void)` | Cartridge entry point (startcode section). Initialises C64 hardware, copies bank 0 to RAM, calls `mainloop()` |
| `void mainloop(void)` | Main application loop. Initialises VIC/screen/UCI, loads config/slots, dispatches to banked modules via `fc3_call` |
| `char reu_probe_barrier(char v)` | `__noinline` identity function; forces the compiler to materialize a value at a real call boundary instead of dead-code-eliminating it — see Oscar64 codegen bug note below |
| `int uboot64_reu_count_pages(void)` | Project-local reimplementation of Oscar64's `<c64/reu.h>` `reu_count_pages()`, routing the probe byte through `reu_probe_barrier()`; used in place of the library function, which is miscompiled at `-O2` (see below) |

#### `src/core.c` — Utilities: screen, string ops, device detection, execution

| Function | Description |
|----------|-------------|
| `void errorexit(const char *msg)` | Display error message and exit to BASIC |
| `void delay(char seconds)` | Wait for specified seconds using CIA1 time-of-day clock |
| `void mid(const char *src, char start, char length, char *dst, char dstlen)` | MID$-style substring copy |
| `char *pathconcat()` | Concatenate `path[]` array to a single path string; uses `uii_get_path()` in UCI mode. For SoftIEC/VICE devices, builds `cd://level1/level2/...` -- double slash, not single: firmware's `iec_path_to_fs_path()` (`software/io/iec/iec_channel.cc` in github.com/GideonZ/1541ultimate) strips a single leading `/` and treats the rest as relative to the drive's *current* directory, not its root; only `//` resolves to true root. A single slash worked for years only because the drive's current directory happened to already be at root the first time a slot ran; it silently breaks once something (e.g. `iec_select_partition()`, firmware 3.15+) has moved the current directory away from root before this command runs (fixed v3.0.1, discovered via the SoftIEC root partition boot-time fix above) |
| `char getkey(char mask)` | Wait for keypress; mask controls which key groups are accepted |
| `void cwin_putat_string_reverse(CharWin *, char x, char y, const char *str, char color)` | Print string in reverse video at screen position |
| `void headertext(const char *subtitle, char time)` | Draw two-line header with title and optional time display |
| `void spinning(char posx, char posy, char cont)` | Draw animated spinner for silent-mode progress indication |
| `char iec_present(char id)` | Test if IEC device `id` responds |
| `char CheckIfUltimateOnID(char id)` | Test if IEC device `id` is an Ultimate emulated drive |
| `char CheckActiveIECdevices()` | Scan IEC bus, populate `iec_devices[]` with active device flags |
| `char dosCommand(char lfn, char drive, char sec_addr, const char *cmd)` | Send DOS command string to an IEC device |
| `char cmd(char device, const char *cmd)` | Send directory change command to IEC device |
| `char iec_select_partition(char device, char partnum)` | Send classic DOS `CP<n>` to select a SoftIEC partition (firmware 3.15+); not a UCI command — see `src/core.c` |
| `const char *getDeviceType(char device)` | Detect and return device type string for IEC device |
| `void DoDemoMode()` | Power down all Ultimate emulated drives not on ID 8 |
| `void execute(char *prg, char device, char boot, char *command)` | Build BASIC LOAD+RUN command sequence in keyboard buffer and exit to BASIC |
| `signed textInput(char xpos, char y, char width, char *str, char size, char val)` | Interactive in-place text input field. `size` is the buffer size (pass `sizeof(buffer)`); the string never exceeds `size - 1` characters (fixed 2026-09-25: `size` used to be treated as the maximum length, so the last allowed character or SHIFT-DEL could write past the buffer) |

#### `src/fileio.c` — Config/slot persistence: REU ↔ USB/SD via UCI

| Function | Description |
|----------|-------------|
| `void CheckStatus(const char *message)` | Check UCI status; call `errorexit()` on failure |
| `char resolve_storage_path(void)` | Scan the storage devices from `uii_scan_media()` (SD first, then USB) for an existing config, or the first present device as a creation fallback; sets `configpath` (ASCII) |
| `void load_reu_with_reroute(char *path, char *reu_image, char reusize)` | Preload a REU image, retrying the real `uii_open_file()` call across USB ports (including the `/usb*/` wildcard prefix) if the stored path has moved; on success calls `uii_load_reu()`/`uii_close_file()`. Any open failure is treated as "keep hunting" (no disk-image-type concern for `.REU` files). Prompts to insert the stick and retry, or F7 to abort to BASIC, if unreachable everywhere |
| `void get_slot_from_reu(char number)` | DMA load slot `n` from REU into `Slot` global |
| `void save_slot_to_reu(char number)` | DMA store `Slot` global to slot `n` in REU |
| `void write_slotsfile(void)` (bank 3) | Write all 18 slots from REU to `dmbslt.new` via UCI in 500-byte chunks, then replace `dmbslt.cfg` (see below) |
| `void read_slotsfile(void)`, `read_slotsfile_verbose(void)` (bank 3) | Read `dmbslt.cfg` via UCI into REU; create default file if absent; exit when it is incomplete or can't be opened |
| `void writeconfigfile(void)` (bank 3) | Write `ConfigStruct` to `dmbcfg.new`, then replace `dmbcfg.cfg` |
| `void readconfigfile(void)` (bank 3) | Read `dmbcfg.cfg` via UCI into `cfg`; create defaults if absent; version-check |

#### `src/petscii_ascii.c` — Character set conversion

| Function | Description |
|----------|-------------|
| `char *AscToPet(char *ascii)` | Convert ASCII string to PETSCII in-place; returns pointer to result |

---

### Bank 1 — Slot menu UI (`bcode1`/`bdata1`)

#### `src/slotmenu.c` — Boot menu, slot editing, boot execution

| Function | Description |
|----------|-------------|
| `char menuslotkey(char slotnumber)` | Convert slot number (0–17) to display key character ('0'–'9', 'a'–'h') |
| `char keytomenuslot(char keypress)` | Convert keypress character to slot number |
| `void menuslotnumnerprint(char slotnumber)` | Print slot key label in reverse video at menu position |
| `void presentmenuslots()` | Render all 18 slot entries on screen |
| `void mainmenu()` | Call `autobootcountdown()` first; if it doesn't auto-boot, draw the boot menu and block until a valid key is pressed; set `menuselect` |
| `char autobootcountdown()` | If a default slot and timeout are configured, show a standalone countdown screen; any keypress cancels (returns 0, menu is shown); timeout with no keypress calls `runbootfrommenu()` directly and returns 1 |
| `char find_default_slot()` | Scan all 18 slots for `isdefault == 1`; return slot number or `0xFF` if none |
| `char bcdtoseconds(char bcd)` | Convert a CIA TOD seconds register (BCD) to a plain binary value |
| `char validkey(char key)` | Check whether a keypress is a valid boot menu choice (F-key or non-empty slot); used by `mainmenu()`'s blocking wait |
| `void pickmenuslot()` | Prompt user to choose a slot for saving a filebrowser selection. A drive B mount or REU preload added to a slot that already launches a program is additive (program fields untouched); a drive A mount on such a slot warns first and only clears the program fields if confirmed, since it replaces the disk the program expects to boot from |
| `void ErrorCheckMmounting()` | Check UCI status after mount operations; call `errorexit()` on failure |
| `void mountimage(char device, char *path, char *image)` | Mount named disk image on IEC device, retrying the real `uii_mount_disk()` call across USB ports (including the `/usb*/` wildcard prefix) if the stored path has moved. `"82,FILE NOT FOUND"` means keep hunting other ports; any other mount failure surfaces immediately via `ErrorCheckMmounting()` |
| `void ToggleDrivePower(char ab, char on)` | Power Ultimate emulated drive A or B on or off |
| `void runbootfrommenu(char select)` | Execute the boot sequence for slot `select`: mount images (via `mountimage()`, rerouting a moved USB stick if needed), load REU (via `load_reu_with_reroute()`, also rerouted), execute program (or command only, if `Slot.file` is empty) |
| `char deletemenuslot()` | Interactive: choose and delete a slot; returns 1 if deleted |
| `char renamemenuslot()` | Interactive: choose and rename a slot; returns 1 if changed |
| `char toggledefaultslot()` | Interactive: choose a slot to set/clear as the auto-boot default; clears any other slot's flag first so only one slot is ever default; returns 1 if changed |
| `void printnewmenuslot(char pos, char select, char *name)` | Render a single slot entry (selected or normal style) during reorder |
| `char reordermenuslot()` | Interactive: reorder slots with cursor keys; circular wrap; returns 1 if changed |
| `char edituserdefinedcommand()` | Interactive: edit the BASIC command field of a slot; prompts for a name first if the slot is empty (creates a command-only slot); returns 1 if changed |
| `void editmenuoptions()` | Top-level edit menu dispatcher (F1 rename, F2 command, F3 reorder, F5 delete, F6 default slot) |
| `void information()` | Show credits/info screen with sprite logo |

#### `src/time.c` — NTP time sync, colour scheme editor, configuration UI

| Function | Description |
|----------|-------------|
| `char CheckStatusTime()` | Check UCI network status after NTP operations |
| `char *UNIX_epoch_to_UII_time(time_t epoch)` | Convert Unix timestamp to Ultimate RTC time string format |
| `void get_ntp_time()` | Open UDP socket, send NTP request, receive response, parse and set RTC |
| `void time_main()` | Entry point for NTP sync at boot; calls `get_ntp_time()` if `cfg.timeon` |
| `char getcolor(char option)` | Return the current colour value for colour scheme element `option` (1–11) |
| `void pushcolor(char option, char color)` | Set colour scheme element `option` to `color` in `cfg.colors` |
| `char editcolors()` | Interactive colour scheme editor; returns 1 if changes made |
| `void edittimeconfig()` | Top-level configuration menu (F1 NTP toggle, F2 start-up messages (3 options), F3 offset, F4 auto-boot timeout, F5 the three NTP servers, F6 colours, F8 SoftIEC root partition toggle) |

#### `src/splash.c` — Startup splash screen (bank 3, `bcode3`/`bdata3`)

In bank 3 since 2026-12-28, to leave room in bank 1 for the larger code of newer Oscar64 versions.

| Function | Description |
|----------|-------------|
| `void show_splash_screen()` | Switch to uppercase charset, display 40×25 splash from ROM data, wait up to 2 seconds for keypress, restore lowercase charset and black colours |

---

### Bank 2 — File browser (`bcode2`/`bdata2`)

#### `src/filebrowse.c` — Directory listing, file selection, disk mounting

| Function | Description |
|----------|-------------|
| `void dir_close(char lfn)` | Close an IEC directory channel |
| `char dir_open(char lfn, unsigned char device, const char *name)` | Open IEC directory `name` for reading (usually `"$"`, or `"$=P"` for a partition listing); skip BASIC load address bytes |
| `void dir_get_element(unsigned long addr)` | DMA load `DirElement` from REU address into `presentdirelement` |
| `void dir_save_element(unsigned long addr)` | DMA store `presentdirelement` to REU address |
| `char dir_readentry_iec(DirElement *)` | Read next IEC directory entry from KERNAL channel; parse CBM type from line |
| `char dir_readentry_uci(DirElement *)` | Read next UCI directory entry from UCI stream; detect type from extension |
| `char dir_read(char sort)` | Read all directory entries into REU linked list; optional insertion sort |
| `char iec_read_partitions(char device, struct PartitionEntry *out, char maxcount)` | Firmware 3.15+: read the SoftIEC partition listing via classic `"$=P"`; see the SoftIEC partition browsing note below for the two firmware-behavior gotchas this had to work around |
| `char dir_read_partition_list(char device)` | Populate the REU-backed directory list with a synthetic "virtual directory" of SoftIEC partitions (one entry per partition, `meta.size` carries the partition number) so the existing browse/select/draw machinery works on it unmodified — see below |
| `const char *fileTypeToStr(char ft)` | Convert CBM file type code to 3-character display string |
| `void CheckMounttype(char *dirname)` | Set `mountflag` based on file extension (.d64/.g64/.d71/.g71/.reu etc.) |
| `void dir_print_id_and_path()` | Render directory header: device ID, disk name/path, trace path |
| `void dir_print_entry(char printpos)` | Render one directory entry line at screen row `printpos` |
| `void dir_draw(char readdir)` | Full directory redraw; optionally re-read directory first |
| `void browse_menu(void)` | Draw key-reference side panel and status toggles |
| `char dir_changedir(char *dirname)` | Navigate into directory or disk image; handles UCI/IEC/mount cases |
| `void browse_updatescreen()` | Clear and fully redraw browser screen |
| `void FindFirstIECDrive()` | Scan IEC bus for first active drive and open its directory |
| `void dir_go_down()` | Scroll cursor down one entry; page if at bottom of screen |
| `void dir_go_up()` | Scroll cursor up one entry; page if at top of screen |
| `void dir_last_of_page()` | Move cursor to last entry on current screen page |
| `void dir_pagedown()` | Advance one full page of entries |
| `void dir_pageup()` | Go back one full page of entries |
| `void dir_top()` | Jump to first entry in directory |
| `void dir_bottom()` | Jump to last entry in directory |
| `void mainLoopBrowse(void)` | Main file browser event loop; starts in UCI mode; exits with `fb_selection_made` set |

---

### Standalone binary — `src/uboot_upd12.c`

Compiled separately as `uboot_upd12.prg`. A standalone C64 PRG (not a cartridge) that migrates v1 configuration files to the v2 format.

| Function | Description |
|----------|-------------|
| `void error(const char *msg)` | Display error and halt |
| `void cwin_putat_string_reverse(...)` | Local copy — same as core.c version |
| `void headertext(const char *subtitle, char time)` | Local copy — same as core.c version |
| `void CheckStatus(const char *message)` | Local copy — UCI status check |
| `void write_slotsfile()` | Write converted slots to v2 format `dmbslt.cfg` |
| `void writeconfigfile()` | Write converted config to v2 format `dmbcfg.cfg` |
| `void read_old_configfile()` | Read v1 `dmbcfg.cfg` into old struct |
| `void read_old_slotsfile()` | Read v1 `dmbslt.cfg` into array of old slot structs |
| `void convert_slot_data()` | Convert each slot from v1 format to v2 `SlotStruct` layout |
| `int main(void)` | Top-level: read v1 files, convert, write v2 files |

---

### Program settings files (bank 1, GitHub #22)

`apply_program_settings()` in `src/slotmenu.c`, called at the start of `runbootfrommenu()` before any mount, applies the slot's program settings file through `uii_load_config()` (`CTRL_CMD_LOAD_CONFIG`, firmware 3.15+), as the firmware's own browser does with `ConfigIO::S_load_associated_config()` when it starts a PRG/CRT. UBoot64 starts programs from BASIC, so the firmware never does this for it.

- **Which file:** a slot with `COMMAND_IMGA` uses `<image_a_file without extension>.cfg` in `image_a_path`; a SoftIEC slot on the root partition (`Slot.partition == RESERVED_ROOT_PARTITION`, `Slot.path` = `"cd:/" + host path`) uses `<Slot.file>.cfg` in the host path, converted from PETSCII to ASCII (`pet2asc_copy()`, inverse of `asc2pet_path()`). Other slots have no Ultimate path. `.usr` is tried after `.cfg` (status 88).
- **Status:** `00` applied ("Settings from …"), `88` no such file (silent), `89` some lines didn't apply (the others did; the reply data is the firmware's parse log, one "Line n:" entry per skipped line, counted and reported as "(n lines skipped)", like the firmware's own browser which skips them silently; common for files made for several models), anything else (e.g. no such command on older firmware) skipped.
- **Switch:** `ConfigStruct.apply_cfg` (offset 263, appended in v4.0.0, default 1), **C** in F5.
- **Side effect handled:** the firmware re-applies ("effectuates") every settings store with pending changes after loading the file. If the drive store is among them, the drive emulation restarts and a mount right after answers `90,DRIVE NOT PRESENT`; `mountimage()` therefore waits up to 5 × 1 s on status 90 before giving up.
- The path buffer `settingspath[MAXPATHLEN]` is a static in plain RAM (bss), not the bank 0 data segment.
- **Baseline (step 2):** `apply_baseline_settings()` (bank 1, called by `mainloop()` via `fc3_call(1, …)` after the conversion block, when `apply_cfg` is on) applies `<configpath>uboot64/uboot64.cfg` (else `.usr`) at every start, quietly unless start-up messages are on. In a folder because firmware 3.15a's `LOAD_CONFIG` can't open a file in the root of a storage device (`/sd/x.cfg` → 88, `/sd/dir/x.cfg` works; tested 2026-10-03) — the same limit applies to images in a storage root in step 1.
- **Library 1.2.1 required:** `uii_load_config()` before 1.2.1 sent the name without its terminating 0, and the firmware reads it as a C string, so the name ran into leftover bytes of an earlier command (a second `LOAD_CONFIG` in one run failed with 88). Found here, fixed in the library.

- **Per-slot file (step 3, format v4):** `Slot.settings`, chosen with **S** on a `.cfg`/`.usr` file in the file browser (UCI mode, or IEC mode on the SoftIEC drive via `iec_fatpath()`; the SoftIEC drive lists `name.cfg` as SEQ under its full name but `name.usr` as `name` with type USR, so `.usr` is added back; `filebrowse.c` passes it to `pickmenuslot()` as `addmountflag = 3` in `imagebpath`/`imagebname`, so no new cross-bank globals). Applied instead of the automatic lookup, for any slot type; a missing file is reported (`load_settings_file_exact()`).

Tested by the E2E boot step: `.cfg` applied, `.usr` fallback, an invalid value (error shown, nothing changed), no file (silent), a per-slot file picked with S winning over the automatic one, and the baseline file, checked over REST with the printer's ink density.

### Programs from UCI mode (bank 3, `src/uciprg.c`)

A slot with `COMMAND_UCIPRG` (0x10) holds an Ultimate path (`Slot.path`, ASCII) and file (`Slot.file`). The file browser makes it from **RETURN** on a `.prg` in UCI mode (`addmountflag = 4`, via `imagebpath`/`imagebname`). At boot `runbootfrommenu()` (bank 1) calls `uciprg_boot()` with `fc3_callret(3, uciprg_boot, 1)`.

First `uciprg_request()` asks the firmware (3.15+) to do it: `PUT /v1/runners:run_prg?file=<path>`, like the cartridges below. The firmware stops the C64, starts its own small boot cartridge, loads the file by DMA and types RUN, then puts the configured cartridge back, switched off. Differences from the REU way:

- No REU, and programs below $0800 work.
- Ultimate Audio (#25): the boot cartridge blocks nothing, but `C64::set_cartridge(NULL)` afterwards applies the limits of the cartridge in the "Cartridge" setting again. So it is available only when that isn't UBoot64 (FC3) or another type that blocks it. From the firmware source, and seen on a U64-II with 3.16 (UltimateDemo2026: found with "Cartridge" empty, not with `uboot64.crt`).
- The firmware can't type the slot's BASIC command or load to another address, and always applies `<program>.cfg`, else `.usr`. `uciprg_request()` therefore does nothing for a slot with a command, for a file not at $0801 with ,1 off, or when `other_settings()` finds such a file that the slot doesn't want (another `Slot.settings`, or "Program .cfg files" off).
- It runs from bank 3: the firmware stops the machine before it changes the ROM, unlike with `run_crt`.

It returns when the program wasn't started, without a message. Then the REU way follows, which also reports a missing file:

1. `uciprg_stage()` reads the file through the UCI into the last 64 KB of the REU (`reu_read_file()`, shared with `src/convert.c`; deliberately not `uii_load_reu_at()`/`uii_file_size()`, which would have to be linked into the full bank 0). Checks: REU ≥ 128 KB, the slot's REU preload image must leave that 64 KB free, file 3..65538 bytes, destination ($0801, or the file's own address with ,1) must fit and must not overlap $C000–$C0FF.
2. It fills `uciprg_dma[7]` (C64 address, REU address, length — the order of the REU registers $DF02–$DF08), `uciprg_end`, `uciprg_link` and sets `uciprg_go`; `uciprg_execute()` builds the keyboard commands (the slot's command, then `RUN`) and calls `fc3_exit()`.
3. `fc3_exit()` (resident at $C000), after the BASIC cold start and after the commands are on screen and in the keyboard buffer, writes the REU registers and arms the transfer with command $81 (execute on a write to $FF00), copies `uciprg_stub` (31 bytes) to the cassette buffer at $033C and jumps there. The stub sets $01 = $34 (all RAM), writes $FF00 (the REU transfer runs into RAM, also under the ROMs and the I/O area), restores $01 = $37, sets $2D/$2E and $AE/$AF to the end, calls LINKPRG ($A533; patched to BIT for a program not at $0801) and jumps to $A474 (READY.). So a program may cover everything from $0800 to $FFFF, including fc3_exit itself and the I/O area (Mandelbrot Upic: $0801-$FFAE); only programs below $0800 are refused. `uciprg_go`, `uciprg_dma` and `uciprg_stub` are initialized globals in bank 0's `data` (RAM from $0900), all read before the transfer; the resident `fc3data` had no room ($E7 of $100 bytes used).

`fc3_callret()` (bank 0, RAM) is `fc3_call()` that maps the caller's bank back afterwards, for calls from a banked ROM into another bank that return. It must be `__noinline`: inlined into the bank 1 caller, the bank switch ran from bank 1's ROM and crashed (§12.2).

Tested by the E2E step "UCI program": a 40 KB BASIC program (copied over UBoot64's own RAM) added with RETURN in the browser, started by the firmware (`SEARCHING FOR` on the screen), its output checked and its `.cfg` applied; then the same slot with a BASIC command, through the REU.

### Cartridges from UCI mode (bank 3, `src/uciprg.c`, and `crt_request()` in bank 0)

A slot with `COMMAND_UCICRT` (0x20) holds the Ultimate path and name of a `.crt` file, like a `COMMAND_UCIPRG` slot (`COMMAND_ULTFILE` is either; no change of the slot format). The browser makes it from **RETURN** on a `.crt` in UCI mode (`addmountflag = 5`). GitHub #26.

1. `ucicrt_boot()` checks that the firmware has the UCI's HTTP target, that the file opens and that it starts with `C64 CARTRIDGE   `. It builds `http://127.0.0.1/v1/runners:run_crt?file=<path>` in `uii_data` (everything but letters, digits and `-./_` as `%xx`) and makes the request header.
2. `crt_request()` sends it as a PUT. The machine restarts with the cartridge before the answer comes, so it returns only on an error.

**`crt_request()` has to be in bank 0, which runs from RAM.** The firmware writes the new cartridge over the ROM of the running one *before* it knows whether it supports its type. After such an error no code of banks 1-3 exists any more, so it prints the message itself and exits to BASIC. The answers 40x come before the file is loaded; only then does it return to bank 3. The first version, all in bank 3, left the machine in BASIC without a message on a damaged file.

`CRT` files are not written to the "Cartridge" setting or to flash: that would replace the user's own setting, and a path to a stick that is gone would then be the start cartridge.

### Bank 3 — Conversion of old files (`bcode3`/`bdata3`)

`src/convert.c` (GitHub issue #23). `convert_old_files()` runs once at start-up when the config file's first byte (`ConfigStruct.version`) is not `CFGVERSION`; `readconfigfile()` no longer exits on an old version. It:

1. rejects version 0 and versions newer than `CFGVERSION` (exits to BASIC with a message);
2. asks "Convert? Y/N" (N exits to BASIC, nothing written);
3. reads both old files into the REU above the slot area (old slots at `$8000`, old config at `$10000`; sizes checked: v1 86/8784 bytes, v2 100/24480, v3 263 or 264/24480);
4. writes `dmbcfg.v<n>`/`dmbslt.v<n>` and verifies them by reading them back into the REU at `$18000` (hence a 128 KB REU minimum) and comparing;
5. converts to format v4: v1 config parsed field by field (big-endian time offset, 80-byte host), v1 slots field by field from the 488-byte `OldSlotStruct` layout; v2/v3 config copied over the defaults (same layout, possibly shorter); v2/v3 slots (1360 bytes) copied up to `partition` (`V3_SLOT_FIELDS`), `settings` empty; v2 additionally gets `partition` zeroed and `reu_path` filled for REU slots — the rules of `uboot_upd12`/`uboot_upd23`;
6. writes the slot file first and the config file last. An interrupted run therefore still finds the old config next time; it recognises an already converted slot file (first byte `CFGVERSION`, current size) and doesn't back it up or convert it again.

`Slot` (1616 bytes) serves as the I/O buffer, so the module needs no RAM of its own beyond small locals. It uses `#include <petscii.h>` like the other modules: without it the string literals would show case-inverted. Size on 2026-10-02: $F53 bytes of the 16 KB bank.

The E2E suite (`tests/e2e`, `old_configs.py`) converts synthetic v1, v2 and v3 sets and checks every converted field and the backups byte for byte, plus the declined path.

---

## 10. Startup Flow
([Back to contents](#contents))

```
main()  [startcode, bank 0 ROM $8060]
  │  C64 hardware init (CIA, VIC, KERNAL via inline ASM)
  │  Copy fc3control ($8200–$8300) → RAM $C000
  │  Copy bank0 ($8300–$C000) → RAM $0900
  └─► mainloop()  [code section, runs from RAM $0900+]
        │  Init VIC, screen (cwin_init), sprite
        │  uii_detect() — abort if no UCI
        │  Wait for USB ready (uii_change_dir loop with CIA timeout)
        │  readconfigfile()                  [bank 3]
        │  Apply colour scheme, set verbose mode
        │  uii_identify(), print firmware info
        │  REU detection
        │  if cfg.version != CFGVERSION:
        │    fc3_call(3, convert_old_files)  [bank 3] — asks, backs up, converts v1/v2
        │  read_slotsfile_verbose()          [bank 3]
        │  uii_parse_deviceinfo() — detect drives
        │  fc3_call(1, time_main)            [bank 1] — NTP sync if enabled
        └─► do/while loop:
              fc3_call(1, mainmenu)          [bank 1]
              ├─ slot key → runbootfrommenu() [bank 1 func, called from bank 0]
              ├─ F1 → fc3_call(2, mainLoopBrowse) [bank 2]
              │         └─ if selection: fc3_call(1, pickmenuslot) [bank 1]
              ├─ F2 → fc3_call(1, information) [bank 1]
              ├─ F3 → fc3_call(1, editmenuoptions) [bank 1]
              ├─ F5 → fc3_call(1, edittimeconfig) [bank 1]
              └─ F7 → fc3_exit() → return to BASIC
```

---

## 11. Key Design Considerations
([Back to contents](#contents))

### No Dynamic Allocation

All data structures are fixed-size. The maximum is bounded at compile time:
- 18 slots × ~1360 bytes = ~24.5 KB in REU
- Directory listing grows dynamically within REU but is bounded by detected REU size
- All string buffers have explicit maximum sizes with `MAXPATHLEN` (256), `MAXFILENAME` (51), `MAXCOMMAND` (81), `MAXMENUNAME` (31), `MAXHOSTLENGTH` (81)

### Character Encoding Boundary

Filenames from UCI arrive in ASCII. The UI uses PETSCII. The conversion point is always at the UCI boundary:
- `AscToPet()` in `src/petscii_ascii.c` converts ASCII → PETSCII for display
- Raw ASCII names are stored in `DirElement.name` for use when passing back to UCI
- IEC drives deliver PETSCII natively; no conversion needed

### strncpy Safety Convention

All `strncpy` calls are immediately followed by explicit null-termination of the last byte:
```c
strncpy(dest, src, MAXLEN - 1);
dest[MAXLEN - 1] = 0;
```
This guards against the case where `src` fills the entire buffer without a null.

### Keyboard Stuffing for Program Execution

Program execution does not use a BASIC interpreter call. Instead, `execute()` in `core.c` builds a string of BASIC commands (LOAD, RUN) and ENTER keypresses into `execute_commands[200]`, then calls `fc3_exit()`. The FC3 exit routine leaves the keyboard buffer primed with these commands, which BASIC then executes naturally at the READY prompt.

### IEC vs UCI Mode

The file browser supports two distinct modes selected by `fb_uci_mode`:
- **UCI mode** (`fb_uci_mode = 1`): browses the Ultimate's native USB filesystem via UCI. No device numbers. Full path available via `uii_get_path()`. Entering a disk image auto-mounts it.
- **IEC mode** (`fb_uci_mode = 0`): reads from a standard CBM IEC drive. Requires directory trace (`D` key) to reconstruct path. Device numbers used.

Mode is toggled with **F3** and switches back automatically when exiting a mounted disk image.

### SoftIEC Partition Browsing (firmware 3.15+)

Firmware 3.15 added CMD-HD-style partitions to the Ultimate's SoftIEC drive. **F4**, in IEC mode on any device, shows a virtual "partition list" — a synthetic directory built by `dir_read_partition_list()` from `iec_read_partitions()`'s data, using the exact same REU-backed `DirElement` list, `dir_draw()`, and cursor-navigation code as a real directory listing. Each virtual entry's `name` is the partition's root path and `meta.size` carries the partition number, so selecting one (`CH_ENTER`) needs no re-parsing: `iec_select_partition()` (classic DOS `CP<n>`) is called with `presentdirelement.meta.size` directly, then a real `dir_read()` shows that partition's contents.

Not gated to a specific devicetype — `F4` and the partition-list logic key off `!fb_uci_mode` alone. `devicetype[device]==U64` was tried first but matched more Ultimate-branded device types than just the SoftIEC drive (spurious hint visibility) and its detection could still be pending at the moment `browse_menu()` ran (hint flakiness); a device with no partition support simply returns none from `iec_read_partitions()` and the error path shows "Could not read partition list."

**Returning to the list:** `partition_depth` (file-scope `char` in `filebrowse.c`, lands in `bdata2` — not the exhausted shared bank-0 pool) tracks how many real subfolders deep the browser is inside the current partition, incremented/decremented alongside every `dir_changedir()` call, independent of the separate dirtrace `depth` counter (which only tracks when `trace==1`, for slot-path recording). `CH_DEL` at `partition_depth==0` shows the partition list again instead of sending a DOS "go up" command — this is *local* bookkeeping, not a query to the firmware, since experimentation suggested "go up from partition root" may not reliably return an error status to detect against.

**Two real bugs found only via live-hardware testing, both fixed 2026-09-06** (see `project_uci315_compat.md` in this session's memory for the full narrative):
1. `petscii.h`'s project-wide global charmap (see §12.5 below) silently corrupted the `"$=P"` open filename and an early hidden-name-filter attempt's string literals. The filter was later dropped entirely (firmware hard-truncates every classic-listing name to 16 characters via `IecPartition::CreateIecName()`, confirmed on hardware — reliable name-based filtering isn't achievable over classic IEC).
2. Partition-number parsing was double-dividing: firmware's `read_dir_entry()` (`iec_channel.cc`) sets `info.size = part_idx*254` internally, but then runs the *same* byte→block conversion used for every normal directory entry (`size = (info.size+253)/254`) before the wire's 16-bit size field is ever written — which divides that `*254` straight back out. The wire value is already the plain partition number; `iec_read_partitions()` originally divided by 254 a second time.

**`CH_F3`'s auto-provisioned partition is triggered by, not on, the F8 toggle:** `cfg.iec_root_partition` is only a saved preference; the actual `uii_add_partition()` call happens the next time `CH_F3` transitions into IEC mode on a `U64` device with `!currentpartition`, not the moment the config screen's F8 key is pressed. This caused real user confusion during testing ("adding doesn't work anymore") when the toggle was flipped without a subsequent fresh F3 transition — worth remembering if this surfaces again.

**The auto-provisioned partition is not persistent.** `uii_add_partition()`/`SOFTIEC_CMD_ADD_PARTITION` only changes the Ultimate's live, in-memory partition table (`IecFileSystem`'s `partitions[]` array in firmware). Persisting to flash (`/Flash/Config/iec_partitions.ipr`, a small JSON file: `{"version":1,"partitions":[{"number":N,"path":"...","name":"..."}]}`) only happens via `IecFileSystem::SavePartitions()`, called exclusively from `MENU_IEC_SAVE_PAR` — a menu action gated on `cmd->user_interface`, i.e. only reachable from the Ultimate's own on-screen UI. There is no UCI command that triggers a save; confirmed on hardware (partition gone after a power cycle unless manually saved), and confirmed as intentional firmware behavior directly by Gideon Zweijtzer (firmware author, 2026-09-07): applies equally to partitions created via UCI or via the Ultimate's own menu UI, by design, since different applications may want different partition sets (hence `SavePartitions()` taking a filename). A future firmware version may add an automatic `.ipr` load per program (mirroring an existing automatic `.cfg`-load-per-program mechanism, unrelated to `CTRL_CMD_LOAD_CONFIG`) — worth revisiting if that ships, since it would let UBoot64 ship its own persisted partition file without ever touching the user's main partition table; not implemented as of this writing since the feature doesn't exist yet. Deliberately not worked around by having UBoot64 read/write this file directly: doing so safely would require a full read-parse-merge-rewrite (to avoid clobbering the user's own saved partitions, like a real second entry found on the test hardware) and a hand-rolled JSON parser (Oscar64 has none) for a format this project doesn't control the evolution of — the failure mode of a parser bug (corrupting the user's real saved partition table) is worse than the current one (an in-memory partition that just needs recreating, harmlessly, every boot). Instead, `CH_F3`'s conflict-check already treats "partition 254 already exists as UBoot64's own" as a match, not a conflict, and `uii_add_partition()` is idempotent — so if the user saves the partition table once via the Ultimate's own UI after UBoot64 creates it, every future boot's check simply recognizes it's already correct and does nothing further, achieving persistence with no additional code. **Firmware 3.15a changed what identifies "already ours" here**: `PR #878` switched the `"$=P"` listing's quoted name field from the partition's root path (`prt->GetRootPath()`, what 3.15 sends) to its configured Name (`prt->GetName()`, what 3.15a+ sends). Since `uii_add_partition(RESERVED_ROOT_PARTITION, UBOOT_PARTITION_NAME, "/")` sets Name `"UBOOT"` and path `"/"`, the conflict-check accepts either string as non-conflicting, so it recognizes UBoot64's own partition correctly on both firmware behaviors without needing to detect the firmware version. Before this fix (present through v3.0.0), 3.15a's listing always reported `"UBOOT"` where the check expected `"/"`, so auto-provisioning always misfired as "already in use by something else" on 3.15a+ — fixed in v3.0.1. An on-screen reminder about this was tried directly after the `uii_add_partition()` call and then removed (2026-09-07): it broke the layout (the side-panel-clearing rect it reused was sized for the main listing pane, not a full-screen message, so its text ran into the side panel) and, on reflection, this behavior belongs in the manual rather than as a runtime interruption users can't preview before turning F8 on — see README.md's F8 section instead.

**`UBOOT_PARTITION_NAME` (`src/core.c`) is a single shared constant, not a `"UBOOT"` literal re-typed at each call site.** Every occurrence of a plain string literal is an independent compile-time transformation under whichever charmap is active at that point in that file; this project's default petscii.h charmap (installed everywhere, case-inverting) gives no guarantee that two textually-identical `"UBOOT"` literals in different files -- or even different functions of the same file -- fold to the same bytes as each other, let alone as `parts[idx].path` (a raw wire string, never charmap-adjusted). This was a real, confirmed-on-hardware bug during 3.15a testing (2026-09-13): the conflict check intermittently misfired against UBoot64's own, correctly-created partition. Fixed by defining `UBOOT_PARTITION_NAME` once, under an identity-charmap override, in `core.c` (bank 0, so both `filebrowse.c` and `slotmenu.c` reference the identical bytes) rather than at each of the three sites (`filebrowse.c`'s create call, `filebrowse.c`'s compare, `slotmenu.c`'s boot-time create) independently.

**Deletion (`SOFTIEC_CMD_DEL_PARTITION`) does not work in practice.** `uii_del_partition()` was implemented (matching firmware's documented wire format exactly) and wired to the F8 "turn root partition option off" prompt in v3.0.1, but confirmed on real hardware -- even from a clean power-cycle state -- that it does not actually remove the partition from the live table, despite firmware's `IecFileSystem::RemovePartition()` looking structurally correct on inspection. Since the wrapper served no other purpose and there's no way to distinguish "confirmed broken" from "some other precondition we're missing" without firmware-side debugging, `uii_del_partition()` was removed entirely rather than left as dead/misleading code. This is not a loss in practice: UBoot64's partitions are never persisted to flash regardless (see above), so a power cycle already clears them -- the F8-off prompt is gone too, since there's nothing it could reliably do.

### SoftIEC Host Paths and Root-Partition Slots (firmware 3.15+, v4.0.0)

Ported from DMBoot v5 (`src/browse.c`), GitHub #14-#17, verified on an Ultimate 64-II with firmware 3.15a (2026-09-28):

- **Per-device check** (`browse_device_setup()`, `filebrowse.c`), whenever a device is chosen in IEC mode: on the SoftIEC drive (`devicetype == U64`), `iec_hostpaths` = the drive answers `SOFTIEC_CMD_GET_FATNAME` with `"$"` (`iec_hostpath()`, `core.c`), `iec_rootfree` = partition 254 is free or UBoot64's own and `uii_add_partition()` accepted it (`iec_root_free()`), `iec_rootok` = both. The flags are uninitialised globals, so they live in bss RAM, not the full shared data segment.
- **Slots on the SoftIEC drive** (#16): with `iec_rootok`, a program/boot slot records partition 254 and the path `"cd://" + host path` (`pathconcat()`), so it works whichever partition or directory the drive is in when the slot starts (tested: the drive left in the user's C64OS partition). Otherwise the old behaviour: browsed partition + dirtrace.
- **Image tracking** (#15): entering a disk image on the SoftIEC drive in IEC mode records its directory (host path) and file name before the `cd`, sets `iec_inimage`, and `imageaid` = drive A; **M** on a file inside it then makes a slot that mounts the image on drive A and runs the file, without the dirtrace. Leaving the image (DEL up to its depth, root, partition or device change) clears it.
- **REU images in IEC mode** (#14): the REU path is the host path, not a `cd` command.
- **`"$=P"` check** (#17): an entry with a file type means the drive does not support partitions (a 1581 image on drive A was tested: "No partitions on this drive"); partition 0 is skipped; numbers above 255 are rejected.
- **Status check**: the SoftIEC target answers with a binary status byte, see `UII_SOFTIEC_OK` and `lib/ultimate-uci-oscar64/docs/UCILIB_MANUAL.md` §14. The first port used `UII_SUCCESS` (as DMBoot does) and every check failed on 3.15a.
- File names: `GET_FATNAME` with a file name returns a constructed name with a type extension on 3.15a, not the existing file (see the manual), so `iec_fatpath()` uses the `"$"` directory plus the IEC name converted to ASCII.

### REU as a Pointer-Based Heap

The file browser uses REU addresses as if they were 32-bit pointers into a flat memory space. The `next` and `prev` fields of `DirMeta` hold raw REU byte addresses. Navigation is always via DMA: to follow a link, call `dir_get_element(meta.next)` which DMA-loads the target element into `presentdirelement`.

This pattern avoids CPU-address space exhaustion for large directories while keeping the code structure similar to a standard linked list.

### Verbose vs Silent Startup

The `cfg.verbose` flag controls startup feedback:
- `verbose = 1`: each startup step prints a text line describing what is happening
- `verbose = 0`: a single `spinning()` animation plays at position (25, 3) while the same steps proceed silently

The config file is read before printing any verbose feedback so that the user's preference takes effect for the very first feedback line.

### Sprite Logo

The sprite is defined in `main.c` as `logo_sprite[64]` in the startcode ROM section, copied to `SpriteData` at `$0340` (the cassette buffer area, repurposed) on startup. It is displayed briefly during the information screen and disabled immediately before the main menu loop begins.

---

## 12. Oscar64 Compiler Quirks and Workarounds
([Back to contents](#contents))

This section documents every known Oscar64 limitation, miscompilation, or non-obvious requirement encountered during development of UBoot64 v2, along with the applied workaround and the location in the source code where it appears.

---

### 12.1 `for`/`continue` Miscompilation — Buffer Zeroing

**Bug:** In certain patterns involving a `for` loop with a `continue` statement, Oscar64's optimiser incorrectly zeroes the contents of a buffer that is referenced inside the loop body before `continue` fires. The result is that subsequent code reading from that buffer sees all-zero data.

**Trigger pattern:**

```c
// BROKEN — Oscar64 zeroes linebuffer before X() can read it
for (len = i; len > 0; len--)
{
    b = linebuffer[len - 1];
    if (b != 0 && b != ' ' && b != 0xA0)
        continue;  // <-- triggers miscompilation
    // ...
}
```

**Symptom:** The IEC directory entry type detection in `dir_readentry_iec()` always fell through to `CBM_T_HEADER` regardless of the actual file extension, because `linebuffer` was all-zero when the type-detection code ran.

**Workaround:** Replace the `for`/`continue` with a `while`/`break`:

```c
// CORRECT — plain while+break avoids the miscompilation
len = i;
while (len > 0)
{
    b = linebuffer[len - 1];
    if (b != 0 && b != ' ' && b != 0xA0)
        break;
    len--;
}
```

**Location:** `src/filebrowse.c`, `dir_readentry_iec()`, around line 294.

---

### 12.2 `__noinline` Required to Control Section Placement of Large Functions

**Quirk:** When Oscar64 inlines a function, the inlined code is placed into the section active at the call site, not the section declared at the function's definition. For `mainloop()`, which must reside in the bank 0 `code` section (copied to RAM at `$0900`), being inlined into `main()` would place it in the `startcode` section (ROM at `$8060`), where it would be unreachable after the bank copy.

**Workaround:** Mark `mainloop()` with `__noinline` to force Oscar64 to always emit it as a separate function in the section where it is defined:

```c
__noinline void mainloop(void)
// Main loop
```

**Why `mainloop()` specifically:** It is the largest function in the project and the natural inlining candidate when called only once from `main()`. All other functions are called from multiple call sites and are not inlined.

**Location:** `src/main.c`, line 160.

---

### 12.3 `volatile char *` Required for All `reu_load` / `reu_store` Calls

**Quirk:** Oscar64's optimiser treats regular pointer arguments as pointing to stable memory. Since REU DMA operates outside the CPU's view of memory, the compiler does not know that a `reu_store` writes data that a subsequent `reu_load` from the same address will read back. Without `volatile`, the optimiser can legally cache values across DMA calls or eliminate what it considers redundant reads.

**Workaround:** Cast all buffer arguments to `(volatile char *)` at every `reu_load` / `reu_store` call site:

```c
reu_load(workaddress, (volatile char *)&presentdirelement.meta,
         sizeof(presentdirelement.meta));
reu_store(previous, (volatile char *)&present, sizeof(present));
```

This suppresses the optimisation and forces the compiler to re-read or re-write the pointed-to memory around every DMA call.

**Location:** `src/filebrowse.c`, all `reu_load` / `reu_store` call sites (~12 occurrences).

**Since v4.0.0 (GitHub issue #18): slot and directory transfers go through `uboot_reu_load()` / `uboot_reu_store()`** (`src/core.c`, bank 0), `__noinline` wrappers with a barrier access. `volatile` alone did not stop the optimiser from moving reads of loaded data before an inlined DMA (seen in DMBoot v5). `__noinline` alone was not enough either: Oscar64 analyses the wrapper body, sees only REU register writes, and in `dir_read()`'s insert-in-between branch moved the write of `bufferdir.meta.next` byte 0 *before* the `uboot_reu_load()` of that struct, so the DMA overwrote it. The barrier (`dp[0] = dp[0];` after the load, a volatile read of `sp[0]` before the store) tells the optimiser the call writes/reads the buffer; verified in the `.asm`. The REU size probes (`main.c` and both upgraders) keep the inline library calls: with register parameters, a loop calling the same function with a multi-byte address can skip setting a parameter byte (DMBoot v5, see `docs/OSCAR64_MANUAL.md`).

---

### 12.4 `volatile` Required on All Memory-Mapped I/O Struct Fields

**Quirk:** The UCI hardware registers are memory-mapped at `$DF1C–$DF1F`. If the struct fields are not declared `volatile`, Oscar64 may cache a register read in a CPU register and reuse the cached value on subsequent reads, missing hardware state changes that occur between C statements.

**Workaround:** All fields in `UII_READ` and `UII_WRITE` are declared `volatile`:

```c
struct UII_READ {
    volatile char status;
    volatile char id;
    volatile char respdata;
    volatile char statusdata;
};

struct UII_WRITE {
    volatile char control;
    volatile char cmddata;
};
```

The bank-switching register at `$DFFF` (the `fc3` macro in `include/fc3.h`) is likewise declared volatile:

```c
#define fc3 (*(volatile char *)0xdfff)
```

**Location:** `lib/ultimate-uci-oscar64/include/ultimate_common_lib.h` (UCI registers), `include/fc3.h` (banking register).

---

### 12.5 Inline Assembly Required for KERNAL Calls with Non-Standard Register Conventions

**Quirk:** Several C64 KERNAL routines use register conventions that Oscar64's C calling convention cannot express, or require precise stack state that a normal C call would disturb. These routines cannot be called from C without inline `__asm` blocks.

**Cases in this project:**

**IEC bus presence detection** (`iec_present()`, `src/core.c`):  
Uses LISTEN (`$FFB1`), SECOND (`$FF93`), and UNLSN (`$FFAE`) with the device ID in the accumulator and reads the KERNAL status register at `$0090`. The result is returned by writing directly to the `accu` pseudo-register (Oscar64's inline-assembly return value variable):

```c
__asm
{
    lda id
    ldy #0
    sty $90         // clear KERNAL status register
    jsr $FFB1       // LISTEN
    lda #$ff
    jsr $FF93       // SECOND
    lda $90         // read status
    bpl iec_pres_active
    jsr $FFAE       // UNLSN
    lda #0
    sta accu
    rts
iec_pres_active:
    jsr $FFAE
    lda #1
    sta accu
    rts
}
```

**C64 hardware initialisation** (`main()`, `src/main.c`):  
The full KERNAL init sequence (init I/O, prepare IRQ, set memory pointers, init video) must be called via `jsr` with specific preconditions — register values, stack pointer, and zero-page pointers — that cannot be set up by Oscar64's C preamble:

```c
__asm
{
    sei
    ldx #$FF
    txs
    jsr $FDA3   // Init I/O
    jsr $FF84   // Prepare IRQ
    // ... set memory pointers ...
    jsr $FD15   // Init I/O (second pass)
    jsr $FF5B   // Init video
    cli
}
```

**Charset switching** (`main()`, `splash.c`):  
Switching between uppercase and lowercase character sets requires calling KERNAL BSOUT (`$FFD2`) with a control code in the accumulator. Oscar64 has no intrinsic for BSOUT:

```c
// Switch to lowercase charset
__asm { lda #14; jsr $FFD2 }

// Switch to uppercase charset
__asm { lda #142; jsr $FFD2 }
```

**Locations:** `src/core.c` (`iec_present()`), `src/main.c` (`main()` startup block), `src/splash.c` (`show_splash_screen()`).

---

### 12.6 `#pragma code`/`#pragma data` Must Precede All Definitions in a File

**Quirk:** Oscar64 processes section pragmas as they are encountered during the single compilation pass. Any variable or function definition that appears before the section pragma is placed into whatever section was active at that point — typically the default BSS or code section, not the intended bank.

**Rule:** Every source file that targets a specific bank must place its `#pragma code(...)` and `#pragma data(...)` directives immediately after the `#include` block, before any `struct`, `static`, variable, or function definition:

```c
// Correct ordering
#include "defines.h"
#include "slotmenu.h"

#pragma code(bcode1)   // All subsequent code → bank 1 ROM
#pragma data(bdata1)   // All subsequent data → bank 1 ROM

char menuslotkey(char slotnumber) { ... }
```

**Special case — `CharWin cw` in `main.c`:** The global `cw` is declared intentionally *before* `#pragma code(code)` so that it lands in the default BSS section (part of the `main` RAM region at `$4900+`) rather than in the bank0 section copied from ROM. This keeps `cw` permanently in RAM and accessible from all banks without occupying space in the bank0 ROM image:

```c
// Regions defined first...
#pragma region(bank0, 0x8300, 0xc000, , 0, { code, data }, 0x0900)

CharWin cw;   // <-- placed in BSS (main region), NOT in bank0

#pragma code(code)    // Only after cw declaration
#pragma data(data)
```

**Location:** `src/main.c` lines 104–110; all other `src/*.c` files for the section ordering rule.

---

### 12.7 `petscii_ascii.c` Must Be in Bank 2, Not Bank 0

**Quirk / design constraint:** `AscToPet()` is only ever called from `src/filebrowse.c` (bank 2). Placing `petscii_ascii.c` in bank 0 (the natural home for shared utilities) would make the 256-byte `ascToPetTable` lookup table and the conversion function consume space in the bank 0 ROM image, which is already under pressure from core utilities, fileio, and the FC3 banking trampoline. A bank 0 placement would also require that each call from bank 2 code goes through RAM (which is fine for bank 0 code), but wastes ROM budget unnecessarily.

**Workaround:** `petscii_ascii.c` declares itself as bank 2:

```c
#pragma code(bcode2)
#pragma data(bdata2)
```

This co-locates the function with its only caller, eliminates any cross-bank call concern, and conserves bank 0 ROM space.

**Consequence:** Code in bank 0 or bank 1 cannot directly call `AscToPet()`. If a future feature needs PETSCII conversion from bank 1, a separate small wrapper or a move to bank 0 would be required.

**Location:** `src/petscii_ascii.c` lines 57–59.

---

### 12.8 `unsigned long` Struct Members Must Be Loaded to a Local Variable Before Conditionals

**Bug:** Oscar64 generates incorrect code when an `unsigned long` struct member is used directly as a boolean condition or in a comparison inside an `if` statement or loop. The most common failure mode is that the check always evaluates as zero (false), regardless of the actual value stored in the struct — which causes navigation through the REU-backed directory list to silently fail.

**Trigger patterns (all broken):**

```c
// BROKEN — direct struct member in if condition
if (!presentdir.firstprint) { ... }
if (presentdir.firstelement && presentdirelement.meta.next) { ... }

// BROKEN — direct struct member in for/while condition
while (presentdirelement.meta.next) { ... }
```

**Workaround:** Always copy the `unsigned long` struct member to a local variable first, then use the local in the condition:

```c
// CORRECT — load to local, then check
unsigned long element;
element = presentdir.firstprint;
if (!element) { ... }

unsigned long nextaddr;
nextaddr = presentdirelement.meta.next;
if (presentdir.firstelement && nextaddr) { ... }
```

The explicit comment in `dir_draw()` documents the root cause:

```c
// Read firstprint into local so the zero-check uses a plain variable
element = presentdir.firstprint;
if (!element)
```

**Where this applies:** Every function in `filebrowse.c` that tests whether a REU list pointer is null before following it. All `unsigned long` values from `DirMeta.next`, `DirMeta.prev`, `Directory.firstprint`, `Directory.firstelement`, `Directory.lastprint`, and `Directory.present` are always loaded into a named local before any boolean check.

**Affected locations** (`src/filebrowse.c`):

| Function | Local variable | Struct member tested |
|----------|---------------|----------------------|
| `dir_draw()` | `element` | `presentdir.firstprint` |
| `dir_draw()` | `nextaddr` | `presentdirelement.meta.next` |
| `dir_go_down()` | `nextaddr` | `presentdirelement.meta.next` |
| `dir_go_up()` | `prevaddr` | `presentdirelement.meta.prev` |
| `dir_last_of_page()` | `nextaddr` | `presentdirelement.meta.next` |
| `dir_pagedown()` | `nextaddr` | `presentdirelement.meta.next` (×2) |
| `dir_pageup()` | `prevaddr` | `presentdirelement.meta.prev` (×2) |
| `dir_bottom()` | `nextaddr` | `presentdirelement.meta.next` (×3) |
| `dir_bottom()` | `prevaddr` | `presentdirelement.meta.prev` |

**Rule for new code:** Never write `if (some_struct.long_field)`, `if (!some_struct.long_field)`, or `while (some_struct.long_field)` when the field is `unsigned long`. Always use an intermediate local.

---

### 12.9 `printf`/`sprintf` Does Not Support the Precision Field

**Limitation:** Oscar64's `printf`/`sprintf` implementation does not support the `.precision` format field. Both the fixed form `"%.16s"` (truncate string to 16 characters) and the dynamic form `"%.*s"` (precision from argument) are silently ignored or produce incorrect output.

This is separate from the `-dNOFLOAT` flag removing float support — even with floats enabled, string precision (`%.Ns`) does not work.

**Broken patterns:**

```c
// BROKEN — %.16s truncation silently ignored
sprintf(buf, "%-16.16s", longname);

// BROKEN — dynamic precision also not supported
cwin_console_printf(&cw, color, "%.*s", width - 1, str + offs);

// BROKEN — %.40s to cap hostname display
cwin_console_printf(&cw, color, "%.40s", cfg.host);
```

**Workaround:** Pre-truncate the string into a fixed-size local buffer using `strncpy` with an explicit null termination, then pass the buffer to `printf`/`sprintf` with a plain `%s`:

```c
// CORRECT — manual truncation before %s
char namebuffer[17];
strncpy(namebuffer, presentdirelement.name, 16);
namebuffer[16] = 0;
sprintf(linebuffer, "%-16s", namebuffer);     // safe: buffer is already bounded
```

For display of fields that must be length-limited at the point of printing, use a scoped temporary buffer:

```c
// CORRECT — scoped buffer for hostname display (time.c)
{
    char hostbuf[41];
    strncpy(hostbuf, cfg.host, 40);
    hostbuf[40] = 0;
    cwin_console_printf(&cw, color, "- NTP server hostname:\n%s\n", hostbuf);
}
```

For windowed text input where the visible slice width varies at runtime, copy the relevant slice into `linebuffer` first:

```c
// CORRECT — slide-window copy, then print as plain %s (core.c textInput)
strncpy(linebuffer, str + offs, width - 1);
linebuffer[width - 1] = 0;
cwin_console_printf(&cw, color, "%s", linebuffer);
```

**Affected locations:**

| File | Function | Workaround applied |
|------|----------|--------------------|
| `src/filebrowse.c` | `dir_print_entry()` | `strncpy(namebuffer, name, 16); namebuffer[16]=0` before `"%-16s"` |
| `src/filebrowse.c` | `dir_print_entry()` | `strncpy(namebuffer, name, 21); namebuffer[21]=0` before `"%-21s"` |
| `src/time.c` | `edittimeconfig()` | Scoped `hostbuf[41]` + `strncpy` before printing hostname |
| `src/core.c` | `textInput()` | `strncpy(linebuffer, str+offs, width-1); linebuffer[width-1]=0` before `"%s"` |

**Rule for new code:** Never use `%.Ns` or `%.*s` in any format string. Always truncate the source string manually before passing it to `sprintf`, `printf`, or `cwin_console_printf`.

---

### 12.10 `petscii.h`'s Global Charmap Corrupts String Literals Used for Wire Protocol Data

**Quirk:** every `src/*.c` file includes `<petscii.h>`, which installs
`#pragma charmap(97, 65, 26)` + `#pragma charmap(65, 97, 26)` — swapping
uppercase/lowercase in every subsequently-compiled **string literal**
(`"..."`), project-wide, for the rest of the compile. This is correct and
necessary for on-screen text: the custom charset this project loads expects
it, and every menu label already relies on it. It is **not** correct for a
string literal that is (a) sent as an IEC/UCI command/filename where
firmware does exact-case matching, or (b) compared via `strcmp`/similar
against data read at runtime from the wire (never charmap-affected, since
it isn't a compile-time literal). **Character literals (`'x'`) are
unaffected** — only double-quoted strings.

Confirmed empirically by extracting strings from the built `.crt`:
`" F1 Dir refr."` (source) compiles to `" f1 dIR REFR."` in the binary —
every letter case-inverted. A source literal `"$=P"`, written assuming
source case equals wire case, actually compiled to `$=p` on the wire — the
opposite of what firmware's case-sensitive `cbmdos_parser.cc` parser
requires for the SoftIEC partition-listing stream (see the "SoftIEC
Partition Browsing" note in §11). The *original* (pre-session) lowercase
`"$=p"` had, non-obviously, already been compiling to the *correct*
uppercase wire bytes all along — "fixing" it to uppercase source was a
regression, caught only by extracting and comparing raw strings from two
successive builds, not by reasoning about the source alone.

**Workaround:** wrap the specific literal in an identity-charmap override,
then write the literal exactly as it should appear on the wire — don't try
to mentally invert the case to compensate, it's easy to get backwards (this
project did, once):

```c
#pragma charmap(97, 97, 26)  // a-z -> a-z (identity)
#pragma charmap(65, 65, 26)  // A-Z -> A-Z (identity)
static const char partition_open_name[] = "$=P";
#pragma charmap(97, 65, 26)  // restore petscii.h
#pragma charmap(65, 97, 26)
```

For an exact-match comparison where the real-world casing convention isn't
verified/consistent (e.g. firmware's own display casing for long
filenames), prefer a case-insensitive compare over guessing a specific case
even under the identity override.

**Verification method:** don't trust source review alone for this class of
bug — extract literal bytes from the *built* binary and compare against
intent: `strings -a -n2 build/uboot64.crt | grep '<expected literal>'`.

**Location:** `src/filebrowse.c`, `iec_read_partitions()`'s
`partition_open_name` (the only wire-facing literal needing this override
in this codebase, since almost everything else uses runtime-built command
strings via `sprintf`, whose literal *format* portions — e.g. `"cp%u"` —
happen to only need case-insensitively-dispatched command verbs and so are
unaffected in practice, not because they're immune to the same mechanism).

---

### 12.11 REU Probe Dead-Code Elimination (Oscar64 `-O2`, commit `3bbffe9`+)

**Quirk:** Oscar64's own `<c64/reu.h>` library function `reu_count_pages()` is
miscompiled at `-O2` by the installed toolchain (confirmed still present as
of commit `0808a62`, 2026-07-18, v1.32.272 — see `~/.claude/oscar64.md` for
the full diagnosis and reproduction). The function's body —
`volatile char c, d; ...; reu_load(0, &d, 1); if (d == 0) { ... }` — has its
entire `if (d == 0)` / `if (d == 0x47)` comparison chain and detection loop
dead-code-eliminated; confirmed via `.asm` inspection: the generated code
goes straight from the second `reu_load()`'s register writes to storing a
stale accumulator value as the return, skipping every branch. Unlike 12.3
above, declaring the locals `volatile` (which `reu_count_pages()` already
does) is not sufficient here, and a `#pragma optimize(push)/(0)/(pop)`
scoped around the *call site* does not fix it either — the elimination
happens regardless.

**Workaround:** route the probe byte through a real, `__noinline`
function-call boundary before each comparison — a genuine call the compiler
cannot see through restores correct codegen:

```c
__noinline char reu_probe_barrier(char v) { return v; }
// then compare reu_probe_barrier(d) instead of d directly
```

**Location:** `src/main.c` — `reu_probe_barrier()` and
`uboot64_reu_count_pages()` (project-local reimplementation of the library
function; `mainloop()` calls this instead of `reu_count_pages()`).

---

### 12.12 Conditional Row-Position Miscompilation (Oscar64 `-O2`)

**Quirk:** a second, structurally similar `-O2` codegen bug, in
`filebrowse.c`'s `browse_menu()`. The function accumulates a screen row
number (`menuy`) via `++menuy` across several `cwin_putat_string()` calls
gated by runtime conditionals (`if (fb_uci_mode)`, `if (inside_mount)`).
Instead of keeping `menuy` as a real, re-read/re-stored variable, the
compiler precomputes multiple candidate row values into register-allocated
temporaries (visible as `T5`-`T8` etc. in the `.asm`) — one per possible
combination of the conditionals — and something in how those candidates get
selected downstream is wrong. Observed on hardware as e.g. a "UCI mode"
label overwriting "Cur Navigate" several lines earlier than intended, with
several lines' worth of `++menuy` increments seemingly vanishing.

**Workaround:** unlike 12.11, a whole-function `#pragma optimize(0)` *does*
fix this one (the miscompilation lives inside the function body itself here,
not across an `inline` library boundary) — confirmed via `.asm` (codegen
changes completely: `menuy` becomes an ordinary `STA`/`LDA` RAM variable) and
on hardware:

```c
#pragma optimize(push)
#pragma optimize(0)
void browse_menu(void)
{ ... }
#pragma optimize(pop)
```

**Location:** `src/filebrowse.c`, `browse_menu()`.

**Pattern to watch for in general (12.11 + 12.12):** both bugs involve a
value that is *conditionally* determined at runtime and *used later* in the
same function — a volatile hardware readback in one case, an accumulated
row counter across `if`-gated increments in the other. If code that
"obviously" depends on a runtime condition behaves as if the condition were
resolved at compile time (branches vanish, or one candidate value is used
unconditionally), suspect this class of `-O2` bug before assuming the C
source is wrong. Diagnose via `.asm`; fix via `#pragma optimize(0)` scoped
to the smallest region that changes the codegen (function definition first;
call-site-only scoping did not work for 12.11), or an `__noinline`
call-boundary barrier if the affected value is a `volatile` local rather
than a whole function's control flow.

---

### 12.13 RAMTAS (`$FD50`) Clears the Software Stack Pointer

`main()` calls the Kernal's RAMTAS, which clears the zero page, after Oscar64's startup code has set its software stack pointer (`__sp`, `$23/$24`). Until 2026-12-28 (so also in v4.0.0) `mainloop()` therefore started with a stack pointer of 0 and its frame at `$FFFx`, under the Kernal ROM: writes go to RAM, reads return ROM. This went unnoticed with the older compiler; with Oscar64 f7bd3d5 it stopped at a blank screen. `main()` now keeps `__sp` on the hardware stack around the call.

### 12.14 Summary Table

| # | Category | File(s) | Workaround |
|---|----------|---------|-----------|
| 12.1 | Miscompilation: `for`/`continue` zeroes buffer | `filebrowse.c` | Replace with `while`/`break` |
| 12.2 | Inlining moves code to wrong ROM section | `main.c` | `__noinline` on `mainloop()` |
| 12.3 | Optimiser elides DMA reads/writes | `filebrowse.c` | `(volatile char *)` cast on all `reu_load`/`reu_store` args |
| 12.4 | Optimiser caches memory-mapped I/O reads | `ultimate_common_lib.h`, `fc3.h` | `volatile` on all register fields |
| 12.5 | KERNAL call register conventions | `core.c`, `main.c`, `splash.c` | `__asm { ... }` inline blocks |
| 12.6 | Section pragma must precede all definitions | All `src/*.c` | Strict include-then-pragma-then-code ordering; `cw` declared before pragma deliberately |
| 12.7 | Bank 0 ROM space budget | `petscii_ascii.c` | Placed in bank 2 alongside its only caller |
| 12.8 | `unsigned long` struct members in conditionals | `filebrowse.c` | Load to local variable before any `if`/loop check |
| 12.9 | `printf`/`sprintf` precision specifier not supported | All files | Pre-truncate with `strncpy` + explicit null, then use `%s` |
| 12.10 | `petscii.h`'s global charmap corrupts wire-facing string literals | `filebrowse.c` | Identity-charmap override around the specific literal |
| 12.11 | REU probe dead-code elimination at `-O2` | `main.c` | `__noinline` call-boundary barrier (`reu_probe_barrier()`) |
| 12.12 | Conditional row-position miscompilation at `-O2` | `filebrowse.c` | Whole-function `#pragma optimize(0)` around `browse_menu()` |

---

## 13. Porting from cc65 (v1) to Oscar64 (v2)
([Back to contents](#contents))

This section catalogues every major category of source change required to migrate UBoot64 from the cc65 toolchain (v1) to Oscar64 (v2). Each category includes a concrete before/after example drawn from the actual v1 and v2 source.

---

### 13.1 Build System: Linker Script → In-Source Pragmas

**cc65 (v1):** The build used two separate tools — `cl65` (compiler) and `ld65` (linker) — plus a linker configuration file (`.cfg`) that named all memory segments (`CODE`, `RODATA`, `DATA`, `BSS`, `CODE1`, `CODE2`, `CODE3`, etc.) and mapped them to FC3 ROM banks. Each source file declared which segment to use via `#pragma code-name` and `#pragma rodata-name`.

**Oscar64 (v2):** A single compiler pass produces the complete cartridge image. Memory layout is declared entirely in source via `#pragma section` and `#pragma region` in `main.c`. No linker script exists.

```c
// v1 cc65 — pragma uses string segment names from .cfg file
#pragma code-name  ("CODE2");
#pragma rodata-name("RODATA2");

// v2 Oscar64 — pragma uses section names defined by region directives
#pragma code(bcode1)
#pragma data(bdata1)
```

The `#pragma compile("file.c")` mechanism in Oscar64 headers replaces the explicit list of source files passed to the cc65 compiler/linker on the command line.

---

### 13.2 Banking: `bankrun()`/`bankout()` → `fc3_call()`/`fc3_exit()`

**cc65 (v1):** Each bank had a single predefined entry point. Cross-bank calls were only possible to those entry points via `bankrun(N)`. The function called on the other bank had no parameters and no return value. `bankout()` exited the cartridge to BASIC.

**Oscar64 (v2):** Any function in any bank can be called directly by name via `fc3_call(bank, function)`. Parameters and return values are passed through shared RAM globals. `fc3_exit()` exits to BASIC.

```c
// v1 cc65 — jump to bank 1's fixed entry point, no function specified
bankrun(1);

// v2 Oscar64 — call a specific named function in bank 1
fc3_call(1, mainLoopBrowse);
fc3_call(1, pickmenuslot);   // any function can be a cross-bank target
```

---

### 13.3 Screen I/O: `conio.h` → CharWin Library

**cc65 (v1):** Screen output used the cc65 `<conio.h>` library, which provides cursor positioning, colour setting, and character output functions that write directly to the C64 screen RAM. These are procedural calls with global implicit state (current colour, cursor position).

**Oscar64 (v2):** Screen output uses Oscar64's `<c64/charwin.h>` CharWin library, which wraps a `CharWin` struct describing a window region. All output functions take a `CharWin*` and a colour argument explicitly.

| cc65 function | Oscar64 equivalent |
|---------------|--------------------|
| `cgetc()` | `cwin_getch()` |
| `cprintf(fmt, ...)` | `cwin_console_printf(&cw, color, fmt, ...)` |
| `cputs(str)` | `cwin_put_string(&cw, str, color)` |
| `cputsxy(x, y, str)` | `cwin_putat_string(&cw, x, y, str, color)` |
| `gotoxy(x, y)` | `cwin_cursor_move(&cw, x, y)` |
| `textcolor(c)` | (pass `color` per-call) |
| `revers(1)` / `revers(0)` | `cwin_putat_string_reverse(...)` |
| `clrscr()` | `cwin_clear(&cw)` |
| `bgcolor(c)` / `bordercolor(c)` | `vic.color_back = c` / `vic.color_border = c` |

```c
// v1 cc65
textcolor(DMB_COLOR_HEADER1);
revers(1);
gotoxy(0, 0);
cprintf("UBoot64:  Boot Menu for Ultimate devices");
revers(0);

// v2 Oscar64
cwin_putat_string_reverse(&cw, 0, 0,
    "UBoot64:  Boot Menu for Ultimate devices",
    cfg.colors.header1);
```

A one-time `cwin_init(&cw, (char *)0x0400, 0, 0, 40, 25)` call replaces cc65's implicit screen initialisation. The `cw` global must be initialised before any CharWin call.

---

### 13.4 Type Names: `BYTE`/`int` → `char`/`unsigned char`

**cc65 (v1):** Used the cc65 `BYTE` typedef (equivalent to `unsigned char`) pervasively, and used `int` for loop counters and function return values where a smaller type would suffice.

**Oscar64 (v2):** Uses `char` and `unsigned char` directly. All loop counters, flags, and small return values are `char` or `unsigned char`. Using `int` (16-bit) or larger types on a 6502 costs significantly more cycles; Oscar64 optimises better when narrow types are used.

```c
// v1 cc65
BYTE pathdevice;
BYTE depth = 0;
int keytomenuslot(char keypress)  { ... }
for (int x = 0; x < 18; ++x)     { ... }

// v2 Oscar64
char pathdevice;
char depth = 0;
char keytomenuslot(char keypress) { ... }
for (char x = 0; x < 18; ++x)    { ... }
```

`size_t` (used for string lengths in `mid()`) was replaced with `char` since no string in this project exceeds 256 bytes.

---

### 13.5 Standard Headers: cc65-Specific → Oscar64-Specific

**cc65 (v1)** used these cc65-only C64 headers:

| cc65 header | Purpose |
|-------------|---------|
| `<cbm.h>` | CBM file I/O, device functions |
| `<conio.h>` | Screen I/O (see §13.3) |
| `<device.h>` | `getcurrentdevice()` |
| `<c64.h>` | C64 hardware registers (VIC, CIA, SID structs) |
| `<errno.h>` | Error codes |

**Oscar64 (v2)** uses these Oscar64 C64 headers:

| Oscar64 header | Purpose |
|----------------|---------|
| `<c64/vic.h>` | VIC-II registers (`vic.color_back`, `vic.color_border`, `vic_setmode()`) |
| `<c64/cia.h>` | CIA registers (`cia1.tods`, `cia1.todt`) |
| `<c64/charwin.h>` | CharWin screen library |
| `<c64/memmap.h>` | Memory banking (`mmap_set(MMAP_ROM)`) |
| `<c64/types.h>` | C64 type aliases |
| `<c64/sprites.h>` | Sprite control (`spr_init`, `spr_set`, `spr_show`) |
| `<c64/reu.h>` | REU DMA (`reu_load`, `reu_store`) |
| `<c64/kernalio.h>` | KERNAL I/O (`krnio_open`, `krnio_chkin`, `krnio_chrin`, `krnio_close`) |

`<stdio.h>`, `<string.h>`, `<stdlib.h>`, `<ctype.h>`, and `<time.h>` remain but with reduced functionality — most notably no float in printf (see §13.10), and no `malloc`/`free` (see §13.6).

---

### 13.6 Memory Management: Dynamic Heap → REU-Backed Fixed Storage

**cc65 (v1):** All 18 slot records were allocated as a contiguous heap block at startup and accessed via a moving pointer:

```c
// v1 cc65 — dynamic allocation in RAM
FirstSlot = calloc(19, SLOTSIZE);   // allocate 18 slots in RAM heap
if (!FirstSlot) { errorexit(); }

// Traverse slots via pointer arithmetic
Slot = FirstSlot;
for (x = 0; x < 18; ++x) {
    uii_write_file((unsigned char *)Slot, SLOTSIZE);
    Slot++;                         // advance to next slot
}
free(FirstSlot);                    // release on exit
```

**Oscar64 (v2):** No `malloc`/`free`. All slot data lives in REU. A single global `Slot` struct acts as a working buffer. Access is via explicit DMA:

```c
// v2 Oscar64 — fixed storage in REU, single working buffer
get_slot_from_reu(x);              // DMA load slot x into global Slot
// ... work with Slot ...
save_slot_to_reu(x);               // DMA store Slot back to REU
```

This change was driven by two factors: Oscar64 does not generate efficient heap code for 6502, and the expanded slot struct (256-byte path fields) made 18 × ~1360 bytes too large to fit in the 64 KB C64 address space alongside the program itself.

---

### 13.7 Directory Listing: CPU Pointer Linked List → REU Address Linked List

**cc65 (v1):** Directory entries were a standard C linked list in RAM. `next` and `prev` were genuine CPU pointers. Traversal was pointer dereference:

```c
// v1 cc65 — standard CPU pointer linked list in RAM
struct DirElement {
    struct cbm_dirent dirent;
    struct DirElement *next;    // CPU pointer
    struct DirElement *prev;    // CPU pointer
};
struct DirElement *allocDir() {
    return (struct DirElement *)malloc(sizeof(struct DirElement));
}
// Traverse: current = current->next;
```

**Oscar64 (v2):** Directory entries are stored in REU. `next` and `prev` hold raw REU byte addresses. Traversal requires a DMA load:

```c
// v2 Oscar64 — REU address linked list
struct DirMeta {
    unsigned long next;   // REU byte address of next entry
    unsigned long prev;   // REU byte address of previous entry
    ...
};
// Traverse: dir_get_element(presentdirelement.meta.next);
//           — this performs a DMA reu_load into presentdirelement
```

This change lifted the practical directory size limit from a few hundred entries (constrained by RAM) to many thousands (constrained only by REU size), at the cost of requiring a DMA round-trip per entry access.

---

### 13.8 UCI Success Check: `uii_success()` → `UII_SUCCESS`

**cc65 (v1):** Success was checked by calling a function:

```c
// v1 cc65
if (!uii_success()) { errorexit(); }
```

**Oscar64 (v2):** Success is a preprocessor macro that directly inspects the status buffer:

```c
// v2 Oscar64
if (!UII_SUCCESS) { errorexit(""); }
// expands to: uii_status[0]=='0' && uii_status[1]=='0'
```

All call sites must be updated. The macro form avoids a function call overhead and is more readable at the call site.

---

### 13.9 Hardware Register Access: `<c64.h>` Structs → Oscar64 Named Structs

**cc65 (v1):** Used cc65's `<c64.h>` register names (CIA time-of-day, VIC colours):

```c
// v1 cc65
cia_seconds   = 0;          // CIA1 TOD seconds register
cia_tensofsec = 0;          // CIA1 TOD tenths register
while (cia_seconds < seconds) { ; }

VIC.bgcolor0    = COLOR_BLACK;
VIC.bordercolor = COLOR_BLACK;
```

**Oscar64 (v2):** Uses Oscar64's typed structs from `<c64/cia.h>` and `<c64/vic.h>`:

```c
// v2 Oscar64
cia1.tods = 0;              // CIA1 TOD seconds
cia1.todt = 0;              // CIA1 TOD tenths
while (cia1.tods < seconds) { ; }

vic.color_back   = VCOL_BLACK;
vic.color_border = VCOL_BLACK;
```

---

### 13.10 Printf Newline Convention and Float Support

**cc65 (v1):** Used `\n\r` (newline + carriage return) in all `printf`/`cprintf` format strings, as required by the cc65 PETSCII output routines. Full `printf` including floating-point and precision specifiers was available.

**Oscar64 (v2):** `cwin_console_printf()` requires only `\n`; the CharWin library handles cursor advancement. Float support is disabled project-wide by the `-dNOFLOAT` compiler flag. Precision specifiers (`%.Ns`) are not supported (see §12.9).

```c
// v1 cc65
printf("\n\rI/O error in %s.\n\r", message);
printf("Writing slot data at %ld.\n\r", count);

// v2 Oscar64
cwin_console_printf(&cw, cfg.colors.text,
    "\nI/O error in %s.\n", message);
cwin_console_printf(&cw, cfg.colors.text,
    "Writing slot data at %ld.", count);
```

All `\n\r` sequences are reduced to `\n`. The colour argument is added to every call. `printf()` is replaced by `cwin_console_printf()` throughout.

---

### 13.11 String Safety: Custom Helper → `strncpy` + Explicit Null

**cc65 (v1):** Used a project-local `StringSafeCopy()` helper that performed a bounds-checked copy:

```c
// v1 cc65
void StringSafeCopy(char *dest, char *src, unsigned char maxlen) {
    strncpy(dest, src, maxlen - 1);
    dest[maxlen - 1] = 0;
}
StringSafeCopy(concat, uii_data, 99);
```

**Oscar64 (v2):** Uses the standard `strncpy` + explicit null pattern directly at each call site (the helper was removed):

```c
// v2 Oscar64
strncpy(concat, uii_data, MAXPATHLEN - 1);
concat[MAXPATHLEN - 1] = 0;
```

The `MAXPATHLEN`, `MAXFILENAME`, etc. constants make the size explicit and consistent without a helper function.

---

### 13.12 Inline Assembly Syntax

**cc65 (v1):** Used GNU-style `__asm__` strings or separate `.s` assembly source files:

```c
// v1 cc65 — inline assembly as a string
__asm__("lda #14\n jsr $FFD2");
```

**Oscar64 (v2):** Uses Oscar64's block `__asm { }` syntax with native assembler mnemonics:

```c
// v2 Oscar64 — block inline assembly
__asm
{
    lda #14
    jsr $FFD2
}
```

Oscar64 `__asm` blocks can reference C local variables by name and use `accu` as the implicit accumulator output register (see §12.5).

---

### 13.13 Slot File I/O: Per-Slot Writes → Chunked REU Transfer

**cc65 (v1):** Slots were small enough (short path strings) to write individually, one per `uii_write_file()` call:

```c
// v1 cc65 — one UCI write per slot
for (x = 0; x < 18; ++x) {
    uii_write_file((unsigned char *)Slot, SLOTSIZE);  // ~128 bytes each
    Slot++;
}
```

**Oscar64 (v2):** Slots expanded to ~1360 bytes each (256-byte path fields), making the total 18 × 1360 ≈ 24 KB. This exceeds the UCI queue limit many times over. Instead, the entire REU slot zone is chunked through a 500-byte buffer:

```c
// v2 Oscar64 — chunked transfer from REU through UCI
while (count < end) {
    reu_load(count, save_buffer, save_length);   // DMA from REU to buffer
    uii_write_file(save_buffer, save_length);    // UCI write ≤ 500 bytes
    count += SAVE_BUF_SIZE;
}
```

The chunk size (`SAVE_BUF_SIZE = 500`) is chosen to stay safely below the UCI data queue limit of 512 bytes.

---

### 13.14 Summary of Porting Changes

| Category | cc65 (v1) | Oscar64 (v2) |
|----------|-----------|--------------|
| Build | `cl65` + `ld65` + `.cfg` linker script | Single `oscar64` pass, pragmas in source |
| Banking | `bankrun(N)` / `bankout()` | `fc3_call(bank, fn)` / `fc3_exit()` |
| Bank section pragma | `#pragma code-name("CODE2")` | `#pragma code(bcode1)` |
| Screen I/O | `conio.h`: `cprintf`, `gotoxy`, `textcolor` | CharWin: `cwin_console_printf`, `cwin_cursor_move` |
| Key input | `cgetc()` | `cwin_getch()` |
| Type `BYTE` | `typedef unsigned char BYTE` | `char` / `unsigned char` directly |
| Slot storage | `calloc()` in RAM heap, pointer arithmetic | REU via `get/save_slot_from/to_reu()` |
| Directory list | `struct DirElement *next` CPU pointers in RAM | `unsigned long next` REU addresses, DMA traversal |
| UCI success | `uii_success()` function | `UII_SUCCESS` macro |
| CIA time-of-day | `cia_seconds`, `cia_tensofsec` | `cia1.tods`, `cia1.todt` |
| VIC registers | `VIC.bgcolor0`, `VIC.bordercolor` | `vic.color_back`, `vic.color_border` |
| Newline | `"\n\r"` | `"\n"` |
| Float/precision printf | Full `printf` with `%.Nf` etc. | No float (`-dNOFLOAT`), no precision field |
| String safety | `StringSafeCopy()` helper | `strncpy()` + `[n]=0` at each call site |
| Inline ASM | `__asm__("...")` string syntax | `__asm { ... }` block syntax |
| Slot file write | Per-slot `uii_write_file(Slot, SLOTSIZE)` | Chunked 500-byte REU→buffer→UCI loop |

// UBoot64 v2:
// Boot menu for C64 Ultimate enabled devices
// Written in 2023 (v1), 2026 (v2) by Xander Mol
// https://github.com/xahmol/UBoot64-v2
// https://www.idreamtin8bits.com/
//
// Inspired by and code used from DraBrowse:
// DraBrowse (db*) is a simple file browser.
// Originally created 2009 by Sascha Bader.
// Used version adapted by Dirk Jagdmann (doj)
// https://github.com/doj/dracopy
//
// Most of code and functionality ported from:
// DMBoot 128:
// Device Manager Boot Menu for the Commodore 128
// Written in 2020-2023 by Xander Mol
// https://github.com/xahmol/DMBoot
//
// Additionally uses code from:
// - Ultimate 64/II+ Command Library
//   Scott Hutter, Francesco Sblendorio
//   https://github.com/xlar54/ultimateii-dos-lib
// - GenCart64 - cc65 Library for C64 cartridges
//   Joseph Rose, a.k.a. Harry Potter
//   https://sourceforge.net/projects/cc65extra/files/memory%20cfgs/
//   Used for inspiration for building C64 cartridge image with CC65
// - Sidekick64 by frntc
//   https://github.com/frntc/Sidekick64/blob/master/Source/Firmware/C64Side/cart.a
//   Used as inspiration for cartridge init and exit code
// - UUC based on Final Cartridge III by Bart van Leeuwen / bvl1999
//   https://github.com/bvl1999/final_cartridge/blob/master/core/init.s
//   Used for inspiration for building C64 cartridge image with CC65
// - ntp2ultimate by MaxPlap
//   https://github.com/MaxPlap/ntp2ultimate
//   Time via NTP code
//
// Requires and made possible by the Ultimate II+ cartridge,
// Created by Gideon Zweijtzer
// https://ultimate64.com/
//
// Bart van Leeuwen: For suggesting the default boot slot with
// configurable auto-boot timeout feature.
//
// The code can be used freely as long as you retain
// a notice describing original source and author.
//
// THE PROGRAMS ARE DISTRIBUTED IN THE HOPE THAT THEY WILL BE USEFUL,
// BUT WITHOUT ANY WARRANTY. USE THEM AT YOUR OWN RISK!

#include <c64/charwin.h>
#include <c64/cia.h>
#include <c64/vic.h>
#include <c64/types.h>
#include <c64/kernalio.h>
#include <c64/reu.h>
#include <petscii.h>
#include <stdio.h>
#include <string.h>
#include <peekpoke.h>
#include <stdlib.h>
#include <ctype.h>
#include <time.h>
#include "defines.h"
#include "fc3.h"
#include "ultimate_common_lib.h"
#include "ultimate_http_lib.h"
#include "ultimate_dos_lib.h"
#include "ultimate_time_lib.h"
#include "ultimate_network_lib.h"
#include "ultimate_softiec_lib.h"
#include "u-time.h"
#include "core.h"

// Switching code generation to bank 0 common routine section
#pragma code(code)
#pragma data(data)

const char *value2hex = "0123456789abcdef";
const char *reg_types[] = {"SEQ", "PRG", "USR", "REL", "VRP"};
const char *oth_types[] = {"DEL", "CBM", "DIR", "LNK", "OTH", "HDR"};
char bad_type[4];

char device = 8;
char linebuffer[100];
char linebuffer2[100];
char DOSstatus[40];

/// string descriptions of enum drive_e
const char *drivetype[LAST_DRIVE_E] = {"", "Pi1541", "1540", "1541", "1551", "1570", "1571", "1581", "1001", "2031", "8040", "sd2iec", "cmd", "vice", "u64"}; /// enum drive_e value for each device 0-19.
char devicetype[MAXDEVID + 1];

// SoftIEC state of the browsed device (firmware 3.15+), set by the file
// browser (src/filebrowse.c, browse_device_setup()), read when a slot is
// made. Uninitialised on purpose: bss, not the full shared data segment.
char iec_hostpaths; // 1 = the drive tells the host path of its directory (SOFTIEC_CMD_GET_FATNAME)
char iec_rootok;    // 1 = slots use UBoot64's root partition + host path (GitHub #16)
char iec_inimage;   // 1 = browsing inside a disk image on the SoftIEC drive

// Generic functions
void print_long(const char *str, char color)
// Print a path or status text at the cursor. cwin_console_printf() formats
// into 200 bytes, which paths and status texts (up to 255) can overflow.
{
  cwin_console_write_string(&cw, str, color);
}

void errorexit(const char *msg)
// Function to exit to BASIC on error
{
  cwin_console_printf(&cw, cfg.colors.text, "\n%s\nPress key to exit to BASIC.\n", msg);
  cwin_getch();
  fc3_exit();
}

void crt_request(char handle)
// Send the prepared web request that starts a cartridge file (ucicrt_boot()
// in src/uciprg.c, bank 3). In bank 0, so in RAM, for a reason: the firmware
// writes the new cartridge over the ROM of the running one before it knows
// whether it can start it. After that no banked code can be called.
// Input:  handle - of the request header
// Output: returns only when the file wasn't touched (status in uii_status);
//         other errors are shown and exit to BASIC
{
  char request[4];
  char *code;

  request[1] = HTTP_CMD_DO_EXCHANGE_RAW;
  request[2] = handle;
  request[3] = UII_HTTP_NO_BODY;
  uii_settarget(TARGET_HTTP);
  uii_sendcommand(request, 4);
  uii_readdata();
  uii_readstatus();
  uii_accept();

  // "HTTP/1.1 404 ..." from the web server: 40x is refused before the file
  // is loaded. "503 ..." without HTTP: the web server wasn't reached.
  if (uii_status[0] != 0x48 || (uii_status[9] == '4' && uii_status[10] == '0'))
  {
    return;
  }
  delay(5); // Accepted: the restart may still come
  code = uii_status + 9;
  code[3] = 0;
  cwin_console_printf(&cw, cfg.colors.error, "The firmware can't start this file (%s).\n", code);
  errorexit("The cartridge type isn't supported, or\nthe file is damaged.");
}

void delay(char seconds)
// Function to wait for specified number of seconds
// Input: seconds - number of seconds to wait
{
  cia1.tods = 0;
  cia1.todt = 0;
  while (cia1.tods < seconds)
  {
    ;
  }
}

void mid(const char *src, char start, char length, char *dst, char dstlen)
// Function to provide MID$ equivalent
// Input: src - source string
//        start - start position (0 = first character)
//        length - number of characters to copy
//        dst - destination string
//        dstlen - length of destination string
{
  char len = min(dstlen - 1, length);

  strncpy(dst, src + start, len);
  dst[len] = 0; // strncpy doesn't null-terminate when source fills the count
}

char iec_hostpath(void)
// Ask the SoftIEC drive for the host path of its current directory
// (SOFTIEC_CMD_GET_FATNAME with "$", firmware 3.15+; correct in any
// partition). Older firmware rejects the command.
// Adapted from DMBoot v5 (src/browse.c, browse_hostpath()).
// Output: 1 with the path (ASCII) in uii_data, else 0
{
  static const char dirname[] = {0x24, 0x00}; // "$"

  uii_softiec_get_fatname(0, dirname);
  return (UII_SOFTIEC_OK && uii_data[0] == '/' && strlen(uii_data) < MAXPATHLEN - 8) ? 1 : 0;
}

void asc2pet_path(char *dst, const char *src, unsigned size)
// Convert an ASCII path from the Ultimate to PETSCII for a DOS command
// (a-z -> $41-$5A, A-Z -> $C1-$DA, the rest unchanged); dst is always
// terminated. Bank 0 copy for pathconcat(): AscToPet() lives in bank 2.
{
  unsigned x = 0;
  char c;

  while (x + 1 < size && src[x])
  {
    c = src[x];
    if (c >= 0x61 && c <= 0x7a)
    {
      c -= 0x20; // ASCII a-z -> PETSCII unshifted letters
    }
    else if (c >= 0x41 && c <= 0x5a)
    {
      c += 0x80; // ASCII A-Z -> PETSCII shifted letters
    }
    dst[x] = c;
    x++;
  }
  dst[x] = 0;
}

char *pathconcat()
// Function to concatenate the path string array to one path string.
// Returns a static buffer (it returned a pointer to a local array before).
{
  static char concat[MAXPATHLEN];
  int x;

  concat[0] = 0;

  if (fb_uci_mode)
  {
    uii_get_path();
    strncpy(concat, uii_data, MAXPATHLEN - 1);
    concat[MAXPATHLEN - 1] = 0; // Ensure zero termination
  }
  else if (iec_rootok && devicetype[pathdevice] == U64 && iec_hostpath())
  {
    // Firmware 3.15+ SoftIEC with UBoot64's root partition (254 at "/"):
    // "cd://" + the host path, used from that partition (the slot records
    // it, see slotmenu.c), so no dirtrace is needed and the slot does not
    // depend on the user's own partitions (GitHub #16). As DMBoot v5
    // (src/browse.c, browse_pathconcat()).
    strcpy(concat, "cd:/");
    asc2pet_path(concat + 4, uii_data, MAXPATHLEN - 5);
    x = strlen(concat);
    if (concat[x - 1] != '/')
    {
      concat[x] = '/';
      concat[x + 1] = 0;
    }
  }
  else
  {
    if (devicetype[pathdevice] == VICE || devicetype[pathdevice] == U64)
    {
      // Double slash, not single: firmware's iec_path_to_fs_path()
      // (software/io/iec/iec_channel.cc in github.com/GideonZ/1541ultimate)
      // strips a single leading "/" and treats what's left as relative to
      // the drive's current directory -- only "//" resolves to the actual
      // partition root. A single slash "worked" for years only because the
      // drive's current directory happened to already be at root the first
      // time this ran; it breaks once something (e.g. iec_select_partition())
      // has moved the current directory away from root first.
      strcat(concat, "cd://");
    }
    else
    {
      strcat(concat, "cd//");
    }
    for (x = 0; x < depth; ++x)
    {
      strncat(concat, path[x], MAXPATHLEN - strlen(concat) - 3);
      strcat(concat, "/");
    }
    concat[MAXPATHLEN - 1] = 0; // Ensure zero termination
  }

  return concat;
}

__noinline void fc3_callret(char bank, void (*func)(), char back)
// fc3_call() for a caller in a banked ROM: maps `back` again after the
// call. Runs from RAM (bank 0), so switching banks here is safe -- hence
// __noinline: inlined into a banked caller, the switch would run from
// that caller's ROM and pull it away (ARCHITECTURE.md 12.2; it crashed).
// Input: bank - bank of func; func - the function; back - caller's bank
{
  fc3_call(bank, func);
  fc3 = back;
}

char getkey(char mask)
// Function to wait for key within input validation mask
// Mask values for input validation (adds up for combinations):
// 00000001 =   1 = Numeric
// 00000010 =   2 = Alpha lowercase
// 00000100 =   4 = Alpha uppercase
// 00001000 =   8 = Up and down
// 00010000 =  16 = Left and right
// 00100000 =  32 = Delete and insert
// 01000000 =  64 = Return
// 10000000 = 128 = Y and N
{
  char keychar;

  do
  {
    keychar = cwin_getch();
  } while (!(mask & 1 && keychar > 47 && keychar < 58) && !(mask & 2 && keychar > 31 && keychar < 96) && !(mask & 4 && keychar > 95 && keychar < 128) && !(mask & 16 && (keychar == 29 || keychar == 157)) && !(mask & 8 && (keychar == 17 || keychar == 145)) && !(mask & 32 && (keychar == 20 || keychar == 148)) && !(mask & 64 && keychar == 13) && !(mask & 128 && (keychar == 78 || keychar == 89)));
  return keychar;
}

// Screen output generic routines

// static char p2smap[] = {0x00, 0x20, 0x00, 0x40, 0x00, 0x60, 0x40, 0x60};
static char p2smap[] = {0x00, 0x00, 0x40, 0x20, 0x80, 0xc0, 0x80, 0x80};
// static char s2pmap[] = {0x40, 0x20, 0x60, 0xa0, 0x40, 0x20, 0x60, 0xa0};
static char s2pmap[] = {0x40, 0x00, 0x20, 0xc0, 0xc0, 0x80, 0xa0, 0x40};

static inline char p2s(char ch)
{
  return ch ^ p2smap[ch >> 5];
}

static inline char s2p(char ch)
{
  return ch ^ s2pmap[ch >> 5];
}

void cwin_putat_string_reverse(CharWin *win, char x, char y, const char *str, char color)
{
  char len = strlen((char *)str);

  if (len > 99)
  {
    len = 99;
  }

  for (char i = 0; i < len; i++)
  {
    linebuffer[i] = p2s(str[i]) | 0x80;
  }

  linebuffer[len] = 0;

  cwin_putat_string_raw(win, x, y, linebuffer, color);
}

void headertext(const char *subtitle, char time)
// Draw header text
// Input: subtitle is text to draw on second line
//        time = 1 to draw time on right side
{
  cwin_fill_rect_raw(&cw, 0, 0, 40, 1, SC_REVSPACE, cfg.colors.header1);
  cwin_fill_rect_raw(&cw, 0, 1, 40, 1, SC_REVSPACE, cfg.colors.header2);
  cwin_putat_string_reverse(&cw, 0, 0, "UBoot64:  Boot Menu for Ultimate devices", cfg.colors.header1);
  cwin_putat_string_reverse(&cw, 0, 1, subtitle, cfg.colors.header2);

  if (time)
  {
    uii_get_time();
    cwin_putat_string_reverse(&cw, 40 - strlen(uii_data), 1, uii_data, cfg.colors.header2);
  }
  else
  {
    cwin_putat_string_reverse(&cw, 40 - strlen(VERSION), 1, VERSION, cfg.colors.header2);
  }
}

void spinning(char posx, char posy, char cont)
// Function to draw a spinner at given position
// Input: posx - X position
//        posy - Y position
//        cont - counter to determine spinner position
{
  const char spinner[4] = {0xbe, 0xbc, 0xac, 0xbb};
  cwin_putat_char(&cw, posx, posy, spinner[cont % 4], cfg.colors.text);
}

// Core device IO and IO routines

char iec_present(char id)
// Function to check if a device is present on given IEC device ID
// Input: id - device ID to check
// Output: 0 = no device, 1 = device present
{
  __asm
  {
	  lda id // Load device ID to check
	  ldy #0 // Clear Y register
	  sty $90 // clear status register (STATUS:= $90 Kernal I/O completion status)
	  jsr $FFB1 // set device to listen (LISTEN:= $FFB1)
	  lda #$ff // load secondary address
	  jsr $FF93 // SECOND:= $FF93 - Send secondary address
	  lda $90 // read status register (STATUS:= $90 Kernal I/O completion status)
	  bpl iec_pres_active // we have a device at this id
	  jsr $FFAE // cleanup, UNLSN:= $FFAE
	  lda #0 // indicate we have no device at this id
	  sta accu // Store in return variable
	  rts
iec_pres_active:
	  jsr $FFAE // cleanup, UNLSN:= $FFAE
    lda #1 // we have a device here.
	  sta accu // Store in return variable
    rts
  }
}

char CheckIfUltimateOnID(char id)
// Check if an ultimate device exists for which powertoggle by UCI is not possible
// Input: id - device ID to check
// Output: value with bits:
//    Bit 0: Exists yes or no
//    Bit 1: Powered on yes or no
//    Bit 2: UCI controllable yes or no
{
  char x;
  char checkvalue;

  for (x = 0; x < 4; x++)
  {
    if (uii_devinfo[x].id == id)
    {
      checkvalue = 1;                                     // Set bit 0 if exists
      checkvalue += (uii_devinfo[x].power) ? 2 : 0;       // Set bit 1 if powered
      checkvalue += (uii_devinfo[x].type < 0x0f) ? 4 : 0; // Set bit 2 if UCI controllable
      return checkvalue;
    }
  }
  return 0; // No Ultimate device on ID
}

char CheckActiveIECdevices()
// Check all non drive A and B IEC devices if they are active or not
// Fill iec_devices array: 0 = not active, 1 = non Ult, 2 = Ult
// return 1 if any non Ultimate is active, 0 for none
{
  char anyactive = 0;
  char iecdevice;
  char x, check;

  // Wipe array
  memset(iec_devices, 0, sizeof(iec_devices));

  // First get Ultimate devices
  if (!uii_parse_deviceinfo())
  {
    errorexit("Getting device info fails.");
  }

  // Check IDs 8 to 30
  for (x = 0; x < 23; x++)
  {
    iecdevice = (x == 22) ? 4 : x + 8;
    check = (CheckIfUltimateOnID(iecdevice));
    if (check)
    {
      if (check > 1)
      {
        iec_devices[x] = check;
        if (check == 3)
          anyactive = 1; // Set anyactive if not UCI controllable and powered
      }
    }
    else
    {
      if (iec_present(iecdevice))
      {
        iec_devices[x] = 1;
        if (x)
          anyactive = 1; // Set on one if not ID 8
      }
    }
  }

  return anyactive;
}

char dosCommand(const char lfn, const char drive, const char sec_addr, const char *cmd)
// Send DOS command - extended
// Input: lfn - logical file number to use (15 is recommended)
//        drive - device number to send command to
//        sec_addr - secondary address to use (15 is recommended)
//        cmd - command string to send
// Output: status code returned by device, or -1 on error
{
  // Send DOS command
  // based on version DraCopy 1.0e, then modified.
  // Created 2009 by Sascha Bader.

  int res;
  krnio_setnam(cmd);
  if (!krnio_open(lfn, drive, sec_addr))
  {
    krnio_close(lfn);
    return krnio_status();
  }

  if (lfn != 15)
  {
    krnio_setnam("");
    if (!krnio_open(15, drive, 15))
    {
      krnio_close(lfn);
      krnio_close(15);
      return krnio_pstatus[15];
    }
  }

  DOSstatus[0] = 0;
  res = krnio_read(15, DOSstatus, sizeof(DOSstatus));

  if (lfn != 15)
  {
    krnio_close(15);
  }
  krnio_close(lfn);

  if (!res)
  {
    return krnio_status();
  }

  return (DOSstatus[0] - 48) * 10 + DOSstatus[1] - 48;
}

char cmd(const char device, const char *cmd)
// Set DOS Command - simplified
// Input: device - device number to send command to
//        cmd - command string to send
// Output: status code returned by device, or -1 on error
{
  // Prepare DOS command
  // based on version DraCopy 1.0e, then modified.
  // Created 2009 by Sascha Bader.

  return dosCommand(15, device, 15, cmd);
}

// The Name UBoot64 gives its own auto-provisioned reserved root partition
// (RESERVED_ROOT_PARTITION, 254) -- both when creating it (uii_add_partition()
// in filebrowse.c and slotmenu.c) and when later recognizing it as "already
// ours" (filebrowse.c's CH_F3 conflict check). A single shared, identity-
// charmap-protected constant, not a literal re-typed at each call site: this
// file's default petscii.h charmap (case-inverting) would otherwise transform
// each independent occurrence of "UBOOT" on its own, with no guarantee they
// fold to the same bytes as each other or as parts[idx].path (a raw,
// charmap-unaffected wire string) -- see feedback_petscii_charmap_string_literals
// in project memory for the general pitfall this avoids.
#pragma charmap(97, 97, 26)  // a-z -> a-z (identity)
#pragma charmap(65, 65, 26)  // A-Z -> A-Z (identity)
const char UBOOT_PARTITION_NAME[] = "UBOOT";
#pragma charmap(97, 65, 26)  // restore petscii.h
#pragma charmap(65, 97, 26)

char iec_select_partition(char device, char partnum)
// Select the current SoftIEC partition via the classic DOS "CP" command
// (firmware 3.15+; see cbmdos_parser.cc's cp_command() in
// github.com/GideonZ/1541ultimate). Only meaningful for devicetype U64.
// Input: device - device number to send command to
//        partnum - partition number to select
// Output: status code returned by device, or -1 on error
{
  sprintf(linebuffer, "cp%u", partnum);
  return cmd(device, linebuffer);
}

// getDeviceType() is only ever called from filebrowse.c (bank 2), so it is
// compiled into bank 2's own code/data section instead of the shared bank-0
// pool -- see project memory project_uci315_compat.md's Step 0.
#pragma code(bcode2)
#pragma data(bdata2)

const char *getDeviceType(const char device)
// Function to get device type string for given device number
// Input: device - device number to check
// Output: Pointer to string with device type, or error string
{
  char idx;

  if (device > sizeof(devicetype))
  {
    return "!d";
  }
  idx = cmd(device, "ui");
  if (idx != 73)
  {
    linebuffer2[0] = 'Q';
    linebuffer2[1] = value2hex[idx >> 4];
    linebuffer2[2] = value2hex[idx & 15];
    linebuffer2[3] = 0;
    return linebuffer2;
  }
  for (idx = 1; idx < LAST_DRIVE_E; ++idx)
  {
    if (strstr(DOSstatus, drivetype[idx]))
    {
      devicetype[device] = idx;
      return drivetype[idx];
    }
  }
  return "!n";
}

#pragma code(code)
#pragma data(data)

// Core operations functions

void DoDemoMode()
// Function to power down all drives but the drive on ID 8
{
  char x;

  // Switch of Ultimate drives A and B if not on ID 8
  if (uii_devinfo[0].exist && uii_devinfo[0].power && uii_devinfo[0].id != 8)
  {
    uii_disable_drive_a();
    cwin_console_printf(&cw, cfg.colors.text, "Power off drive A: %s\n", (UII_SUCCESS) ? "Yes" : "No");
  }
  if (uii_devinfo[1].exist && uii_devinfo[1].power && uii_devinfo[1].id != 8)
  {
    uii_disable_drive_b();
    cwin_console_printf(&cw, cfg.colors.text, "Power off drive B: %s\n", (UII_SUCCESS) ? "Yes" : "No");
  }

  // Ask user to disable other drives if needed
  while (CheckActiveIECdevices())
  {
    cwin_put_string(&cw, "Switch off ID ", cfg.colors.text);
    for (x = 1; x < 23; x++)
    {
      if (iec_devices[x] && iec_devices[x] < 4)
      {
        cwin_console_printf(&cw, cfg.colors.text, "%02d ", (x == 22) ? 4 : x + 8);
      }
    }
    cwin_put_string(&cw, "and press key.", cfg.colors.text);
    cwin_cursor_newline(&cw);
    cwin_getch();
  }
  cwin_put_string(&cw, "Success in powering down all drives but ID 8.", cfg.colors.text);
  cwin_cursor_newline(&cw);
}

void execute(char *prg, char device, char boot, char *command)
// Routine to execute or boot chosen file or dir
// Input:
// prg:     Filename
// device:  device number
// boot:    Execute flag
//          bit 0: Mount flag
//          bit 1: Load with ,1
// command: User defined command to be executed before execution.
//          Empty is no command.
{
  unsigned int pos = 2;
  char numberenter = 2;
  char x;

  // Check if demo mode is active
  if (boot & EXEC_DEMO)
  {
    DoDemoMode();
  }

  // First output two enters
  execute_commands[0] = 0x0d;
  execute_commands[1] = 0x0d;

  // Output user defined command if needed
  if (strlen(command) != 0)
  {
    strncpy(execute_commands + pos, command, 80);
    pos += strlen(command);
    // BASIC prints an empty line and READY. after the command, so the next
    // line to execute has to be three rows down
    execute_commands[pos++] = 0x0d;
    execute_commands[pos++] = 0x0d;
    execute_commands[pos++] = 0x0d;
    numberenter++;
  }

  // Output load and run commands, unless this is a mount/command-only slot
  // with no program to launch: land in BASIC READY. after the command instead.
  if (strlen(prg) == 0)
  {
    execute_commands[pos] = 0;
  }
  else if (boot & EXEC_COMMA1)
  {
    // Load with ,1
    sprintf(execute_commands + pos, "load\"%s\",%i,1%c%c%c%c%crun%c%c", prg, device, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0);
  }
  else
  {
    // Load without ,1
    sprintf(execute_commands + pos, "load\"%s\",%i%c%c%c%c%crun%c%c", prg, device, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0);
  }

  // put CRs in keyboard buffer staging area
  for (x = 0; x < numberenter; x++)
  {
    execute_keys[x] = 0x0d;
  }
  execute_keys[x] = 0;

  // exit, which will execute the BASIC LOAD above
  fc3_exit();
}

// textInput() is only ever called from time.c and slotmenu.c (both bank 1),
// so it is compiled into bank 1's own code/data section instead of the
// shared bank-0 pool -- see project memory project_uci315_compat.md's Step 0.
#pragma code(bcode1)
#pragma data(bdata1)

signed textInput(char xpos, char ypos, char width, char *str, char size, char validation)
/**
 * input/modify a string.
 * based on version DraCopy 1.0e, then modified.
 * Created 2009 by Sascha Bader.
 * @param[in] xpos screen x where input starts.
 * @param[in] ypos screen y where input starts.
 * @param[in,out] str string that is edited, it can have content.
 * @param[in] size size of the buffer @p str in bytes (pass sizeof(buffer)).
 *                 The string never grows beyond size - 1 characters, so the
 *                 buffer can never overflow.
 * @return -1 if input was aborted.
 * @return >= 0 length of edited string @p str.
 */
// Added input: Validation  =   0   All printable characters allowed
//                          +   1   Numbers allowed only
//                          +   2   Also alphabet allowed (lower and uppercase)
//                          +   4   Also wildcards * and ? allowed
//                          Add numbers to combine or 0 for no validation
//              width:      =   width of input viewport, can be less than size
//
// Fix (2026-09-25): size used to mean "maximum length" while callers passed
// the buffer size, so typing the last allowed character wrote the
// terminator one byte past the buffer, and SHIFT-DEL (insert) on a string of
// size - 1 characters shifted up to str[size + 1]. Now size is the buffer
// size, the maximum length is size - 1 and every write is bounds-checked.
{
  char c;
  char len;
  char maxlen;
  char idx;
  char valid = 0;
  char offs = 0;

  if (size < 2)
  {
    return -1;
  }
  maxlen = size - 1;

  // Make sure the incoming string is terminated inside the buffer
  str[maxlen] = 0;
  idx = strlen(str);

  while (1)
  {
    // Calculate offset for viewing long string in viewport based on cursor pos
    if (idx + 1 > width)
    {
      offs = idx + 1 - width;
    }
    else
    {
      offs = 0;
    }
    len = strlen(str);

    // Clear viewport
    cwin_cursor_move(&cw, xpos, ypos);
    cwin_fill_rect_raw(&cw, xpos, ypos, width, 1, SC_SPACE, cfg.colors.text_input);

    // Print viweable part of string
    cwin_cursor_move(&cw, xpos, ypos);
    strncpy(linebuffer, str + offs, width - 1);
    linebuffer[width - 1] = 0;
    cwin_console_printf(&cw, cfg.colors.text_input, "%s", linebuffer);

    // Print cursor
    cwin_cursor_move(&cw, xpos + idx - offs, ypos);
    cwin_cursor_show(&cw, 1);

    // Get key for input
    c = cwin_getch();

    switch (c)
    {
    case CH_ESC:
    case CH_STOP:
      cwin_cursor_show(&cw, 0);
      return -1;

    case CH_ENTER:
      cwin_cursor_show(&cw, 0);
      cwin_cursor_move(&cw, xpos, ypos);
      cwin_fill_rect_raw(&cw, xpos, ypos, width, 1, SC_SPACE, cfg.colors.text_input);
      strncpy(linebuffer, str + offs, width - 1);
      linebuffer[width - 1] = 0;
      cwin_console_printf(&cw, cfg.colors.text_input, "%s", linebuffer);
      return len;

    case CH_DEL:
      if (idx)
      {
        // Shift the tail including the terminator one position left
        memmove(str + idx - 1, str + idx, len - idx + 1);
        --idx;
      }
      break;

    case CH_INS:
      if (len < maxlen && len > 0 && idx < len)
      {
        // Shift the tail including the terminator one position right;
        // len < maxlen guarantees str[len + 1] is inside the buffer
        memmove(str + idx + 1, str + idx, len - idx + 1);
        str[idx] = ' ';
      }
      break;

    case CH_CURS_LEFT:
      if (idx)
      {
        --idx;
      }
      break;

    case CH_CURS_RIGHT:
      if (idx < len)
      {
        ++idx;
      }
      break;

    default:
      valid = 0;

      // No validation apart from check if it isnot a control character
      if (!validation)
      {
        if ((c > 31 && c < 128) || (c > 159 && c < 256))
        {
          valid = 1;
        }
      }
      /// Validation on numbers only
      if ((validation & 1) && c > 47 && c < 58)
      {
        valid = 1;
      }
      // Validation on alphabet only lowercase
      if ((validation & 2) && c > 64 && c < 91)
      {
        valid = 1;
      }
      // Validation on alphabet only uppercase
      if ((validation & 2) && c > 96 && c < 123)
      {
        valid = 1;
      }
      // Validation on wildcards * and ?
      if ((validation & 4) && (c == 42 || c == 63))
      {
        valid = 1;
      }
      if (valid)
      {
        if (idx < len)
        {
          // Overwrite inside the string
          str[idx] = c;
          ++idx;
        }
        else if (len < maxlen)
        {
          // Append at the end, terminator stays inside the buffer
          str[idx] = c;
          ++idx;
          str[idx] = 0;
        }
      }
      break;
    }
  }
  return 0;
}

#pragma code(code)
#pragma data(data)

// REU transfers for data the caller reads or writes right after the DMA
// (slots, directory list). Never inline these: with an inlined reu_load,
// Oscar64 -O2 may move reads of the loaded data before the DMA (seen in
// DMBoot v5, GitHub issue #18, docs/OSCAR64_MANUAL.md). The REU size probe in
// main.c keeps the inline library calls (register-parameter bug in loops).
// __noinline alone is not enough: Oscar64 still sees that the body only
// writes REU registers and moved a write to the destination struct before
// the load (dir_read() insert-in-between, seen in the .asm). The barrier
// accesses make the DMA's memory access visible to the optimizer.
__noinline void uboot_reu_load(unsigned long raddr, volatile char *dp, unsigned length)
{
  reu_load(raddr, dp, length);
  dp[0] = dp[0]; // Barrier: tells the optimizer this call writes *dp
}

__noinline void uboot_reu_store(unsigned long raddr, const volatile char *sp, unsigned length)
{
  volatile char barrier = sp[0]; // Barrier: tells the optimizer this call reads *sp

  reu_store(raddr, sp, length);
}

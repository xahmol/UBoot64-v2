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

// Includes
#include <c64/charwin.h>
#include <c64/cia.h>
#include <c64/vic.h>
#include <c64/types.h>
#include <c64/kernalio.h>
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
#include "ultimate_dos_lib.h"
#include "ultimate_time_lib.h"
#include "ultimate_network_lib.h"
#include "u-time.h"
#include "core.h"

// Switching code generation to bank 0 common routine section
#pragma code(code)
#pragma data(data)

// Config file I/O functions
void CheckStatus(const char *message)
// Function to check UII+ status and print error box if applicable
{
  if (!UII_SUCCESS)
  {
    cwin_console_printf(&cw, cfg.colors.text, "\nI/O error in %s.\n", message);
    print_long("\nStatus: ", cfg.colors.text);
    print_long(uii_status, cfg.colors.text);
    uii_abort();
    errorexit("");
  }
}

char read_status_ok(void)
// Take the status of a file read, after its data (uii_readdata()), and
// accept the packet. A read that went well has no status text at all.
// Output: 1 = the read went well, 0 = error (text in uii_status)
{
  uii_readstatus();
  uii_accept();
  return !uii_status[0] || UII_SUCCESS;
}

// File names while a new file is written, see replace_file()
char configtempname[11] = "dmbcfg.new";
char slottempname[11] = "dmbslt.new";

// The firmware's status for a file that isn't there (FR_NO_FILE in its
// file_system.cc, the same text since at least 3.7). Lower case here:
// petscii.h's charmap makes it the upper case ASCII the firmware sends.
#define FILE_MISSING (strcmp((const char *)uii_status, "file doesn't exist") == 0)

char resolve_storage_path(void)
// Find the storage device for the config and slot files. The devices
// present come from one listing of the Ultimate's root directory
// (uii_scan_media(): every "sd*" and "usb*" entry, as lower case ASCII
// paths such as "/usb0/"), tried SD first, then the USB devices in
// listing order. Before v4.0.0 this tried the fixed list /sd/, /usb0/,
// /usb1/, /usb2/ with a change_dir each, and missed other USB names.
// Sets configpath to the first device where the config file already
// exists, or -- if none has it -- the first device present, so callers
// can create fresh files there.
// Output: 3 = there may be a config file, but it can't be opened (status in
//         uii_status, device in configpath),
//         2 = existing config found, 1 = no config found but a device is
//         present (configpath set to it), 0 = no device present at all.
{
  char drives[UII_MAX_DRIVES][UII_DRIVE_PATH_LEN];
  char count;
  char pass;
  char x;
  char issd;
  char firstpresent = 0xFF;

  if (!uii_scan_media(drives, &count))
  {
    return 0;
  }

  // Pass 0 tries the SD card, pass 1 the rest. Raw ASCII bytes, since
  // the petscii.h charmap would change 's' and 'd' in a char literal.
  for (pass = 0; pass < 2; pass++)
  {
    for (x = 0; x < count; x++)
    {
      issd = drives[x][1] == 0x73 && drives[x][2] == 0x64; // "/sd"
      if (issd != (pass == 0) || strlen(drives[x]) > 7) // must fit configpath
      {
        continue;
      }
      uii_change_dir(drives[x]);
      if (!UII_SUCCESS)
      {
        continue;
      }
      if (firstpresent == 0xFF)
      {
        firstpresent = x;
      }
      uii_open_file(0x01, configfilename);
      if (FILE_MISSING)
      {
        // Interrupted between delete and rename (replace_file())?
        uii_rename_file(configtempname, configfilename);
        if (!UII_SUCCESS)
        {
          continue;
        }
        uii_open_file(0x01, configfilename);
      }
      strcpy(configpath, drives[x]);
      if (UII_SUCCESS)
      {
        uii_close_file();
        return 2;
      }
      return 3; // Never take this for "no config": defaults would replace it
    }
  }

  if (firstpresent != 0xFF)
  {
    strcpy(configpath, drives[firstpresent]);
    return 1;
  }
  return 0;
}

// load_reu_with_reroute() is only ever called from slotmenu.c (bank 1), so
// it is compiled into bank 1's own code/data section instead of the shared
// bank-0 pool -- see project memory project_uci315_compat.md's Step 0.
#pragma code(bcode1)
#pragma data(bdata1)

void load_reu_with_reroute(char *path, char *reu_image, char reusize)
// Preload a REU image, retrying across USB ports if the stored path has
// moved. The retry loop drives the real uii_open_file() call itself (not
// a separate directory-only probe): two prior attempts at a dedicated
// existence check (uii_open_file() misused as a probe, then
// uii_file_stat()) both broke real disk-image mounts elsewhere on this
// firmware in undocumented ways, so this uses the actual operation
// directly instead. Unlike disk images (see mountimage()), a plain .REU
// file has no "wrong type" failure mode, so any open failure here is
// treated uniformly as "keep hunting" -- no status-code distinction
// needed. A "/usbX/"-shaped prefix (checked structurally: "/usb" + one
// char + "/" -- covers literal "/usb0|1|2/" ports AND the Ultimate
// firmware's own "/usb*/" wildcard alias for "whichever single USB stick
// is present") is retried against the numbered USB ports by swapping the
// prefix in place (no scratch buffer needed, the prefixes share the same
// length); a wildcard prefix never matches a specific port number, so
// none gets excluded and all three are tried. On total failure, prompts
// to insert the stick and retry, or F7 to abort to BASIC.
{
  char origport;
  char x;
  char found = 0;

  for (;;)
  {
    uii_change_dir(path);
    if (UII_SUCCESS)
    {
      uii_open_file(1, reu_image);
      if (UII_SUCCESS)
      {
        found = 1;
      }
    }

    if (!found && memcmp(path, storagepaths[1], 4) == 0 && path[5] == '/') // "/usbX/" shape
    {
      origport = 0xFF;
      for (x = 1; x < 4; x++) // storagepaths[1..3] = usb0..2; [0]=sd excluded
      {
        if (memcmp(path, storagepaths[x], 6) == 0)
        {
          origport = x;
          break;
        }
      }

      for (x = 1; x < 4 && !found; x++)
      {
        if (x == origport)
        {
          continue;
        }
        memcpy(path, storagepaths[x], 6); // same-length prefix swap, suffix untouched
        uii_change_dir(path);
        if (UII_SUCCESS)
        {
          uii_open_file(1, reu_image);
          if (UII_SUCCESS)
          {
            print_long("\nRerouted to ", cfg.colors.text);
            print_long(path, cfg.colors.text);
            print_long("\n", cfg.colors.text);
            delay(2);
            found = 1;
          }
        }
      }
    }

    if (found)
    {
      break;
    }

    cwin_console_printf(&cw, cfg.colors.text, "\nInsert USB stick. Key=retry, F7=BASIC\n");
    if (cwin_getch() == CH_F7)
    {
      errorexit("USB stick not found.");
    }
  }

  // The status of the load must stay in uii_status for the caller, so the
  // file is closed only when it went well: "00,OK", or "02,REQUEST
  // TRUNCATED", the usual answer (uii_load_reu() of the library
  // up to 1.5.0 always asks for more than 16 MB)
  uii_load_reu(reusize);
  if (uii_status[0] == '0')
  {
    uii_close_file();
  }
}

#pragma code(code)
#pragma data(data)

void get_slot_from_reu(char number)
// Function to get slot with specified number from REU
// Input: number - slot number to get
{
  unsigned long address;

  if (number > SLOTS - 1)
  {
    return;
  }

  address = number * sizeof(Slot) + SLOT_REU_START;

  uboot_reu_load(address, (char *)&Slot, sizeof(Slot));
}

void save_slot_to_reu(char number)
// Function to save slot with specified number to REU
// Input: number - slot number to save
{
  unsigned long address;

  if (number > SLOTS - 1)
  {
    return;
  }

  address = number * sizeof(Slot) + SLOT_REU_START;

  uboot_reu_store(address, (char *)&Slot, sizeof(Slot));
}

// The config and slot file functions are in bank 3: bank 0 is full. From
// bank 0 call them with fc3_call(3, f), from bank 1 with
// fc3_callret(3, f, 1).
#pragma code(bcode3)
#pragma data(bdata3)

__noinline static void slot_progress(const char *format, long count, char verbose)
// Show progress on line 8, or the spinner with start-up messages off
// Input: format - text with one %ld; count - its value
//        verbose - 0 = show nothing
{
  if (!verbose)
  {
    return;
  }
  if (cfg.verbose)
  {
    cwin_cursor_move(&cw, 0, 8);
    cwin_console_printf(&cw, cfg.colors.text, format, count);
  }
  else
  {
    spinning(25, 3, verbosecounter++);
  }
}

__noinline static void file_problem(const char *what, const char *advice)
// Report a problem with a config or slot file and exit to BASIC
{
  cwin_console_printf(&cw, cfg.colors.error, "\n%s\n", what);
  print_long("Status: ", cfg.colors.text);
  print_long(uii_status, cfg.colors.text);
  uii_abort();
  errorexit(advice);
}

__noinline static void replace_file(char *tempname, char *name, long size)
// Put a completely written new file in place of the old one. The old file
// is deleted only when the new one has its full size: the firmware's write
// command answers "00,OK" on a full disk too (it ignores a short write).
// When this is interrupted between the delete and the rename, the next
// start renames the new file (resolve_storage_path(), load_slots()).
// Input: tempname - the new file, closed; name - its final name
//        size - the bytes it must have
{
  long count = 0;
  unsigned got;
  unsigned bytesread;

  uii_open_file(0x01, tempname);
  if (UII_SUCCESS)
  {
    do
    {
      got = 0;
      uii_read_file(0x7000);
      while (uii_isdataavailable() || uii_ismoredataavailable())
      {
        bytesread = uii_readdata();
        if (!read_status_ok())
        {
          got = 0; // the size will not match
          count = -1;
          break;
        }
        got += bytesread;
      }
      count += got;
    } while (got && count <= size);
    uii_close_file();
  }
  if (count != size)
  {
    uii_delete_file(tempname);
    file_problem("Saving failed. Is the disk full?", "Your old file is unchanged.");
  }

  uii_delete_file(name); // Fails when there is none yet: fine
  uii_rename_file(tempname, name);
  CheckStatus("renaming the new file");
}

__noinline static void store_slots(char verbose)
// Write the slots in the REU to the slot file
// Input: verbose - if non-zero, print status messages
{
  long count = SLOT_REU_START;
  long end = SLOT_REU_START + (sizeof(Slot) * SLOTS);
  char save_buffer[SAVE_BUF_SIZE];
  unsigned save_length = SAVE_BUF_SIZE;

  // Go to proper dir
  uii_change_dir(configpath);
  CheckStatus("opening the storage device");

  uii_delete_file(slottempname); // Left over from an interrupted save
  uii_open_file(0x06, slottempname);
  CheckStatus("creating the slot file");

  // UCI data queue is 512 bytes max; SAVE_BUF_SIZE (500) keeps each write within that limit
  while (count < end)
  {
    slot_progress("Writing slot data at %ld.", count, verbose);
    if (end - count < SAVE_BUF_SIZE)
    {
      save_length = end - count;
    }
    uboot_reu_load(count, save_buffer, save_length);
    uii_write_file(save_buffer, save_length);
    CheckStatus("writing slots");
    count += save_length;
  }

  uii_close_file();
  CheckStatus("closing the slot file");
  replace_file(slottempname, slotfilename, end - SLOT_REU_START);
}

void write_slotsfile(void)
// Save the slots, without status messages
{
  store_slots(0);
}

__noinline static void load_slots(char verbose)
// Read the slot file into the REU, or create it when there is none.
// Exits to BASIC when it can't be read completely.
// Input: verbose - if non-zero, print status messages
{
  char x;
  long count = SLOT_REU_START;
  long end = SLOT_REU_START + (sizeof(Slot) * SLOTS);
  unsigned bytesread;
  unsigned got;

  // Go to proper dir
  uii_change_dir(configpath);

  uii_open_file(0x01, slotfilename);
  if (FILE_MISSING)
  {
    // Interrupted between delete and rename (replace_file())?
    uii_rename_file(slottempname, slotfilename);
    if (UII_SUCCESS)
    {
      uii_open_file(0x01, slotfilename);
    }
  }

  if (FILE_MISSING)
  {
    // Create slot with default values
    memset(&Slot, 0, sizeof(Slot));
    Slot.cfgvs = CFGVERSION;
    Slot.isdefault = 0;
    Slot.partition = 0; // Explicit: firmware 3.15+ SoftIEC partition, none by default
    strncpy(Slot.padding, "uboot64 x mol", 11); // Padding to make structure size a multiple of 16

    for (x = 0; x < SLOTS; ++x)
    {
      slot_progress("Creating slot %2ld", x + 1, verbose);
      save_slot_to_reu(x);
    }
    cwin_fill_rect_raw(&cw, 0, 8, 40, 1, SC_SPACE, cfg.colors.text);
    store_slots(verbose);
    return;
  }

  // Any other error: there is a slot file, so don't write a new one over it
  if (!UII_SUCCESS)
  {
    file_problem("Can't open the slot file dmbslt.cfg.", "Nothing was changed.");
  }

  // UCI returns data in chunks up to DATA_QUEUE_SZ (512); drain until full
  // file is read. A pass without data is the end of the file.
  do
  {
    got = 0;
    uii_read_file(sizeof(Slot) * SLOTS);

    while (uii_isdataavailable() || uii_ismoredataavailable())
    {
      bytesread = uii_readdata();
      if (!read_status_ok())
      {
        CheckStatus("reading slots");
      }
      if (count + bytesread > end)
      {
        bytesread = end - count;
      }
      if (bytesread)
      {
        uboot_reu_store(count, uii_data, bytesread);
        count += bytesread;
        got += bytesread;
      }
      slot_progress("Reading slot data to %ld.", count, verbose);
    }
  } while (got && count < end);

  uii_close_file();

  if (count != end)
  {
    // Slot files of older formats are shorter too, but those come with an
    // older config file, which convert_old_files() handles before this
    file_problem("The slot file dmbslt.cfg is incomplete\nor has an older format.",
                 "Put back a good copy, or delete it to\nstart with empty slots.");
  }

  // Up to v4.0.0 a deleted slot got format version 0, also after it was
  // filled again
  for (x = 0; x < SLOTS; ++x)
  {
    get_slot_from_reu(x);
    if (Slot.cfgvs == 0)
    {
      Slot.cfgvs = CFGVERSION;
      save_slot_to_reu(x);
    }
  }

  get_slot_from_reu(0);
  if (Slot.cfgvs != CFGVERSION)
  {
    file_problem("The slot file dmbslt.cfg has another\nformat.", "Put back a good copy, or delete it to\nstart with empty slots.");
  }
}

void read_slotsfile_verbose(void)
// Read the slot file at start-up, with status messages
{
  load_slots(1);
}

void read_slotsfile(void)
// Read the slot file again, without status messages
{
  load_slots(0);
}

void writeconfigfile(void)
// Function to write config file
{
  uii_change_dir(configpath);
  CheckStatus("opening the storage device");
  uii_delete_file(configtempname); // Left over from an interrupted save
  uii_open_file(0x06, configtempname);
  CheckStatus("creating the config file");
  uii_write_file((char *)&cfg, sizeof(cfg));
  CheckStatus("writing config");
  uii_close_file();
  replace_file(configtempname, configfilename, sizeof(cfg));
}

void readconfigfile(void)
// Function to read config file
{
  unsigned bytesread;

  // Go to proper dir
  uii_change_dir(configpath);

  // Open config file
  uii_open_file(0x01, configfilename);

  // Write a config file with default values if no file is found
  if (FILE_MISSING)
  {
    if(cfg.verbose)
    {
      cwin_cursor_move(&cw, 0, 8);
      cwin_console_printf(&cw, cfg.colors.text, "No config file found, writing defaults.");
    }
    else
    {
      spinning(25, 3, verbosecounter++);
    }
    writeconfigfile();
    cwin_fill_rect_raw(&cw, 0, 8, 40, 1, SC_SPACE, cfg.colors.text);
    return;
  }

  // Any other error: there is a config file, so don't write defaults over it
  if (!UII_SUCCESS)
  {
    file_problem("Can't open the config file dmbcfg.cfg.", "Nothing was changed.");
  }

  uii_read_file(sizeof(cfg));
  bytesread = uii_readdata();
  if (!read_status_ok())
  {
    CheckStatus("reading config");
  }

  // Read variables from read data. Older config files may be shorter than
  // the current struct (additive fields appended since); copy only the
  // bytes actually read, so newly added tail fields keep the defaults
  // mainloop() set before this call (e.g. the NTP servers 2 and 3) instead
  // of picking up stale bytes left over in uii_data from a previous UCI
  // call. Only called once at start-up, right after those defaults.
  memcpy(&cfg, uii_data, min((unsigned)sizeof(cfg), bytesread));

  // An old (or unknown) format is converted later in mainloop(), after
  // REU detection: convert_old_files() (src/convert.c, bank 3) needs the
  // REU, and re-reads the old file itself.
  uii_close_file();
}

#pragma code(code)
#pragma data(data)

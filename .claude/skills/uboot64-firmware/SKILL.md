---
name: uboot64-firmware
description: UBoot64's known patterns with the Ultimate firmware - UCI statuses and handshake, SoftIEC listings, partitions and paths, GET_DRVINFO, settings files, NTP, FC3 cartridge limits, and what changed in 3.15a and 3.16. Load before changing UCI, SoftIEC, mount or NTP code, when a new firmware appears, and in every code sweep.
---

# Ultimate firmware: known patterns

## Assessing a new firmware
- Compare the tags in GideonZ/1541ultimate, not the release notes:
  `git diff <old> <new> -- software/io/command_interface software/io/network
  software/io/iec software/filemanager software/io/c64`; then the open issues.
- Then the E2E suite on both machines. Record the result here.

## Status formats differ per target
- DOS and control: text, "00,OK" (`UII_SUCCESS`); SoftIEC: one binary byte
  (`UII_SOFTIEC_OK`). Some DOS errors are text without a number.
- Rule: check every status, or say in a comment why not.

## GET_DRVINFO: what is in the list
- Up to 3.15a the SoftIEC and printer entries were cut off
  (GideonZ/1541ultimate#941); 3.16 sends them.
- Effect on 3.16: the start-up screen shows SoftIEC and Printer lines, and
  `CheckActiveIECdevices()` takes those IDs from the list instead of probing the
  bus with `iec_present()`.
- Rule: code must work with and without these entries.

## SoftIEC listings
- "$=P": up to 3.15a a "BLOCKS FREE" line ends the partition list; 3.16 ends it
  with the BASIC end marker only. `iec_read_partitions()` accepts both.
- The quoted name is the root path on 3.15, the partition's name since 3.15a.
- 3.16: the link's low byte is no longer always 1 (size remainder, 2-255, never
  0); the header names the listed directory; hidden files are left out; `*` before
  the type of an unclosed file; .P00-style files are listed by their inner name.
- Rule: take only a zero first link byte as the end; the type is the three
  characters before an optional `<`.

## SoftIEC paths
- `cd:/x` is relative to the drive's current directory, `cd://x` is absolute.
- Parent directory: `cd_`; a name is given as `cd:name`.
- Partition 254 lives in memory only: add it again before every use.
- `GET_FATNAME` with a file name builds a name; use "$" plus the listed name.
- 3.16: "IEC Drive" has Enabled, UCI Only and Disabled; Disabled also refuses
  the UCI SoftIEC commands.

## Files in use (3.16)
- Rename, delete and rewrite of a file that is open for writing, or of an image
  still in use as a file system, answer an error (locked).
- Rule: close the file before `uii_delete_file()` and before writing it again;
  check the status.

## Mount right after a settings file or drive change
- Symptom: "90,DRIVE NOT PRESENT" for a moment.
- Rule: retry the real mount call; no `uii_file_stat()` as a test (it answers
  "not found" for every name on 3.15a).

## Settings files (CTRL_CMD_LOAD_CONFIG)
- The name needs its terminating 0 (library 1.3.0 and later send it).
- 3.15a cannot open a file in the root of a storage device; not tried on 3.16.

## Waiting for network data
- 3.16 answers a socket read at once when there is nothing (40 ms before).
- Rule: wait by time, never by number of reads (`ntp_from_host()`: one second
  before each of its four reads).

## DATA_ACCEPTED can be lost (GideonZ/1541ultimate#1278, open on 2026-12-28)
- Rule: after an accept, wait until bit 1 of $DF1C is clear, as `uii_accept()`
  does. Own handshake code must do the same.

## Final Cartridge III subtype 1
- The firmware switches Ultimate Audio off for UBoot64's cartridge type, also in
  3.16 (#25). REU and UCI stay available.

## File statuses: open, write, rename
- Symptom: the user's file replaced by defaults, a loop that never ends, or a cut
  off file after "00,OK".
- Causes: any open error was taken for "no file"; a read past the end gives 0
  bytes and no error; WRITE_DATA ignores a short write (disk full).
- Rule: "missing" is only `FILE DOESN'T EXIST` (`FILE_MISSING`, `src/fileio.c`);
  stop on a pass without data; write to a `.new` file, check its size, delete the
  old one, rename (`replace_file()`).

## The C64 can call its own Ultimate's REST API (tested 2026-12-28, 3.16)
- UCI HTTP target, `http://127.0.0.1/v1/...` or the own address. `PUT
  /v1/runners:run_crt?file=<path>` starts another cartridge; a missing file
  answers 404 and nothing happens. Not tested on 3.15, nor with a network
  password or without a network.
- `run_crt` writes the new file over the running cartridge's ROM before it checks
  the type: after an error (not 40x) no banked code can be called.
- Rule: check the file first; send the request from bank 0 (RAM) and end in BASIC
  on such an error (`crt_request()`, `src/core.c`, #26).

## run_prg: what comes after the start (3.16)
- `run_prg` uses the firmware's own boot cartridge, then puts the configured
  cartridge back with its limits: no Ultimate Audio when "Cartridge" is UBoot64.
- It applies `<program>.cfg`, else `.usr`, by itself, always.
- Rule: `other_settings()` (`src/uciprg.c`) before asking; the REU way otherwise.

## Mounting: what the firmware checks (3.16)
- MOUNT_DISK answers "00,OK" for a file that is no disk image; a missing file
  gives an error.
- `uii_load_reu()` of the library up to 1.5.0 always asks for 16 MB plus the size,
  so "02,REQUEST TRUNCATED" is its normal answer, not a failure.
- Rule: check the status, but don't rely on it to find a damaged image (#31).

## Extensions and case
- `AscToPet()` gives $C1-$DA for ASCII capitals, lower case gives $41-$5A.
- Case: `.D64` in capitals wasn't recognised as an image; the golden screen had
  recorded that as right.
- Rule: compare extensions with `(c & 0x7f) | 0x20` against lower case ASCII
  numbers (`CheckMounttype()`).

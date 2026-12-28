---
name: uboot64-oscar64
description: UBoot64's known Oscar64 patterns - -O2 miscompilations and their workarounds, full cartridge banks, section placement, charmap in string literals, compiler version. Load before changing C code in src/ or include/, before a compiler update, and in every code sweep.
---

# Oscar64 and cartridge banks: known patterns

Details and examples: docs/ARCHITECTURE.md section 12, docs/OSCAR64_MANUAL.md.

## A bank is full
- Symptom: `error 3034: Could not place object`, often naming an unrelated object.
- Cause: banks 0 and 1 are nearly full (bank 1: 80 bytes free
  until the splash screen moved to bank 3 on 2026-12-28, about 2 KB since);
  the shared `data` section has no slack.
- Case (2026-12-28): the config and slot file functions moved from bank 0 to
  bank 3 for the same reason: call them with `fc3_call`/`fc3_callret`.
- Rule: new code goes to bank 3 (about 6.5 KB free) or bank 2; no new persistent
  cross-bank globals in `data`; uninitialised globals go to bss, which has room.
  Never change the optimisation level to save space (user: it caused crashes).
- Check: the lines ending in `bank0`..`bank3` in `build/uboot64.map`.

## A compiler update changes size and code
- Case (2026-12-28): upstream f7bd3d5 made bank 1 432 bytes too large (fixed by
  moving `src/splash.c` to bank 3), and exposed the lost stack pointer below. It
  also asserts (NumberSet.h:50) on the library's `reu_count_pages()` at -O2.
  With both fixes the E2E suite passes on the U64-II with f7bd3d5.
- Rule: build with the installed compiler; try another one in a scratch copy with
  `make CC=<path>/bin/oscar64`; the full E2E on both machines before adopting it.
- Source: DMBoot's regression with 546b627; docs/OSCAR64_MANUAL.md.

## Kernal RAMTAS clears the software stack pointer
- Symptom: blank screen at start-up, interrupts off; `$23/$24` near `$FFFx`.
- Cause: `main()` calls `$FD50`, which clears the zero page after Oscar64's
  startup has set `__sp`; stack frames then lie under the Kernal ROM. Also in
  v4.0.0, where it went unnoticed.
- Rule: keep `__sp` on the hardware stack around `$FD50` (`src/main.c`).
- Check: VICE, break at `$0900`: `$23/$24` must be about `$76A0`.

## REU transfers the optimiser does not see
- Symptom: stale or overwritten data around `reu_load`/`reu_store`.
- Rule: use `uboot_reu_load()`/`uboot_reu_store()` (`__noinline` plus a barrier
  access). Only the REU size probes call the library inline.
- Source: #18, ARCHITECTURE 12.3.

## The library's reu_count_pages()
- Symptom: "no REU" on a machine that has one.
- Rule: always `uboot64_reu_count_pages()`, also in the standalone upgraders.
- Check: `grep -rn reu_count_pages src`. Source: ARCHITECTURE 12.11.

## unsigned long struct members in a condition
- Symptom: a test is always false; list navigation stops.
- Rule: copy the member to a local first, then test the local.
- Source: ARCHITECTURE 12.8.

## for/continue zeroes a buffer; row counters under conditions
- Symptom: an empty buffer after a scan loop; menu lines on the wrong row.
- Rule: `while`/`break` for the scan; `#pragma optimize(0)` around the whole
  function for the row counter (`browse_menu()`).
- Source: ARCHITECTURE 12.1, 12.12.

## String literals sent or compared as bytes
- Symptom: a command or name comparison never matches; case looks inverted.
- Cause: petscii.h's charmap swaps case in every string literal, in all files.
- Rule: identity charmap around the literal, or byte values; one shared constant,
  not the same literal in several files (`UBOOT_PARTITION_NAME`).
- Source: ARCHITECTURE 12.10.

## Inlined code lands in the caller's section
- Symptom: a function runs from the wrong bank, or hangs after the bank switch.
- Rule: `__noinline` for functions that must stay in their bank; section pragmas
  after the includes and before all definitions; cross-bank calls by `fc3_call()`.
- Source: ARCHITECTURE 12.2, 12.6.

## Returned pointers to local arrays
- Cases: `AscToPet()` (#4), `UNIX_epoch_to_UII_time()` (#5), `pathconcat()`.
- Rule: the caller passes the buffer and its size; or a `static` buffer.

## char too small
- Cases: block sizes modulo 256 (#8), a `char` index over a longer string (#4).
- Rule: `unsigned` for sizes and for indexes into anything over 255 bytes.

## One range check copied to many places
- Case: `key > 64 && key < 91` for slot keys in eight places; I-Z then read and
  wrote past the 18 slots.
- Rule: `isslotkey()` (`src/slotmenu.c`), derived from `SLOTS`.

## Slot data in the REU is overwritten by a REU image
- Case: after a REU preload and a failed program start, the menu saved parts of
  the image as slots.
- Rule: every way back to the menu after a REU load calls `read_slotsfile()`.

## Struct padding is not zero in saved files
- Case: `Slot.padding` held a text, so the new `partition` field read as 117.
- Rule: check what old versions wrote there; bump `CFGVERSION` and convert
  (`src/convert.c`, both upgraders in step).

## cwin_console_printf() has a 200-byte buffer
- Case: paths and status texts (up to 255) ran over the stack (#32).
- Rule: `print_long()` (`src/core.c`) for a path or `uii_status`; formats only for
  texts with a known length.

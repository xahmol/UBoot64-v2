---
name: uboot64-e2e
description: UBoot64's known test pitfalls on real Ultimates - lost keys, screens read too early, run_crt, golden screens per firmware, REST memory reads during UCI traffic, restoring the user's files. Load before running or changing tests/e2e, when a run fails once, and before any test on a device.
---

# E2E tests on real hardware: known patterns

Reference: tests/e2e/README.md; machines: CLAUDE.md "Hardware testing".

## The device is the user's
- Rule: only the main conversation uses the Ultimates, after the user agrees; ask
  first, another session may be using them. Never put a `timeout` around a run.
- The suite backs up the config and slots and restores them; after an interrupted
  run `make e2e-restore` first.
- A test that needs other files or settings notes the old state and restores it.

## Keys sent too early or lost
- Symptom: a step waits for a screen that never comes.
- Cause: keys sent during a redraw or before the reset are lost.
- Rule: wait for the old screen to go, then for the expected one; send a key again
  only if the screen did not change at all.

## Fixed pauses
- Rule: poll a condition with a long upper limit and a clear message. Do not wait
  for a "stable" screen when a cursor blinks.

## Golden screens and firmware versions
- Case: 3.16 lists SoftIEC and the printer at start-up, 3.15a does not.
- Rule: before updating a golden, explain the difference; mask or handle what
  depends on the firmware, so both versions pass.

## Reading memory while the C64 uses the UCI
- Firmware after 3.16 (master, 2026-12-25) reads live: bytes of a running UCI
  transfer can be lost or doubled (GideonZ/1541ultimate#1256). Not in 3.16.
- Rule: on such firmware read with `mode=stop`, or not during UCI traffic.

## Tests that run an older build
- Rule: the test starts the build it tests (`run_crt` with the file as body) and
  checks the version line; after a failed build there is no new .crt.

## A failure that is already known
- #24: rare hang in the IEC scan after a conversion ("IRQ STOPPED" after the
  drive list). Check that it is this one before searching further; whether 3.16
  changes it is not known.

## Deleting a mounted image fails on 3.16
- Symptom: `could not remove /SD/E2ETEST: 550`, with `E2E.D64` left in it.
- Cause: firmware 3.16 did not delete the image while drive A had it mounted
  (3.15a did).
- Rule: restore or empty the drive first, then delete (`boot_steps()`).
- Source: run of 2026-12-28 on the U64-II.

## Lines prepared on the BASIC screen
- Case: a slot's command ran, its program didn't (v4.0.0 and before): BASIC prints
  an empty line and READY. after a command, so the next line belongs three rows down.
- Rule: test a slot with a command, not only without (`command_step`).

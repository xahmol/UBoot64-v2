#!/usr/bin/env python3
"""End-to-end test of uboot64.crt on real Ultimate hardware.

Starts the cartridge over the REST API, presses keys on the C64
keyboard matrix (POST /v1/machine:input, firmware 3.15+), reads the text
screen from C64 memory and compares it with golden screen dumps in
golden/ (see screen.py for the format).

The run starts from a fresh first-run state: it backs up UBoot64's
config and slot files from every storage device of the Ultimate (FTP),
deletes them, runs the steps, then deletes whatever the run created and
restores the backups. The backups are kept in build/e2e/backup/<host>/
until the restore has been verified, so an interrupted run can be
repaired with --restore.

Modelled on mandelbrot-upic's tests/e2e (Christian Gleissner, PR #2):
standard library only, steps as a table, --update writes new goldens.

Usage:
    tests/e2e/run_e2e.py --device 192.168.1.148 [--device ...] [--update]
    tests/e2e/run_e2e.py --device 192.168.1.148 --restore
"""

import argparse
import json
import os
import struct
import re
import shutil
import sys
import time

import crt
import d64
import old_configs
from screen import Screen, diff
from ultimate import Ultimate, UltimateError

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
GOLDEN = os.path.join(HERE, "golden")
OUT = os.path.join(REPO, "build", "e2e")

CONFIG_FILES = ("dmbcfg.cfg", "dmbslt.cfg")
# Backups the built-in conversion writes (src/convert.c)
CONVERT_BACKUPS = ("dmbcfg.v1", "dmbslt.v1", "dmbcfg.v2", "dmbslt.v2", "dmbcfg.v3", "dmbslt.v3")
# New files on their way to replace the old ones (replace_file() in src/fileio.c)
TEMP_FILES = ("dmbcfg.new", "dmbslt.new")
STORAGES = ("sd", "usb0", "usb1", "usb2", "usb3")

# ConfigStruct offsets (include/defines.h)
CFG_TIMEOUTIDX = 99
CFG_APPLY_CFG = 263

# Header row 1, columns 20-39: the clock (or version) on every screen.
CLOCK = (1, 20, 40)

EXEC_MOUNT = 0x01  # SlotStruct.runboot: run from the mounted image

F2 = ["left_shift", "f1"]  # shifted function keys are chords
F4 = ["left_shift", "f3"]


class StepFailed(Exception):
    pass


def _same_screen(a, b):
    """Same text and colours, apart from the header clock row."""
    return (a.codes[:40] + a.codes[80:] == b.codes[:40] + b.codes[80:]
            and a.colours[:40] + a.colours[80:] == b.colours[:40] + b.colours[80:])


class DeviceRun:
    def __init__(self, host, args):
        self.u = Ultimate(host, args.password)
        self.host = host
        self.args = args
        self.failures = []
        self.backup_dir = os.path.join(OUT, "backup", host)
        self.capture_dir = os.path.join(OUT, host)

    # --- Output ---------------------------------------------------------

    def log(self, msg):
        print("[%s] %s" % (self.host, msg), flush=True)

    def fail(self, msg):
        self.log("FAIL " + msg)
        self.failures.append(msg)

    # --- Screen ---------------------------------------------------------

    def screen(self, colours=True):
        """The text screen; colours=False skips the colour RAM read (half the
        REST requests, for frequent polling)."""
        return Screen(self.u.read_memory(0x0400, 1000),
                      self.u.read_memory(0xD800, 1000) if colours else bytes(1000))

    def wait_for(self, check, what, timeout=15.0, stable=True):
        """Wait until check(screen) holds and, if stable is set, the
        screen is the same on two reads in a row (not for a screen with
        a blinking cursor)."""
        deadline = time.monotonic() + timeout
        last = None
        while time.monotonic() < deadline:
            s = self.screen()
            if check(s):
                if not stable or last is not None and s.codes == last.codes and s.colours == last.colours:
                    return s
                last = s
            else:
                last = None
            time.sleep(0.3)
        raise StepFailed("timed out waiting for %s; %s; screen:\n%s"
                         % (what, self.diagnose(), self.screen().text()))

    def diagnose(self):
        """Machine state after a timeout, to tell a hang from a slow screen:
        whether the jiffy clock runs (IRQ), Kernal status $90, the IEC
        lines in $DD00. Zero page and stack go to build/e2e/<host>/."""
        try:
            j1 = self.u.read_memory(0xA0, 3)
            time.sleep(1.0)
            j2 = self.u.read_memory(0xA0, 3)
            zp = self.u.read_memory(0x0000, 0x200)
            dd00 = self.u.read_memory(0xDD00, 1)[0]
            # CIA 1 and 2 (timers, as the Kernal's serial timeouts use them),
            # and $7F00-$7FFF, where Oscar64 keeps function locals
            extra = self.u.read_memory(0xDC00, 16) + self.u.read_memory(0xDD00, 16) + self.u.read_memory(0x7F00, 0x100)
            os.makedirs(self.capture_dir, exist_ok=True)
            name = os.path.join(self.capture_dir, "timeout-%s.bin" % time.strftime("%Y%m%d-%H%M%S"))
            with open(name, "wb") as f:
                f.write(zp + extra)
            return "IRQ %s, $90=%02x, $DD00=%02x, $0000-$01FF, CIAs, $7F00-$7FFF in %s" % (
                "running" if j1 != j2 else "STOPPED", zp[0x90], dd00, os.path.relpath(name, REPO))
        except UltimateError as e:
            return "no diagnosis: %s" % e

    def wait_text(self, text, row=None, timeout=15.0, stable=True):
        return self.wait_for(lambda s: s.contains(text, row), repr(text), timeout, stable)

    def keys(self, keys, text, row=None, timeout=5.0, retry=True, stable=True):
        """Tap keys, then wait for text on the screen."""
        return self.keys_until(keys, lambda s: s.contains(text, row), repr(text), timeout, retry, stable)

    def keys_until(self, keys, check, what, timeout=5.0, retry=True, stable=True):
        """Tap keys, then wait until check(screen) holds.

        A tap can be lost. When retry is set and, after timeout, the screen
        is still exactly as before the tap (the clock row aside), the taps
        are sent once more. If the screen changed, the key did arrive and
        the screen is just slow: then it waits longer instead, since
        repeating the key would act twice (seen on the Ultimate 64 Elite).
        """
        before = self.screen()
        self.u.tap_keys(keys)
        time.sleep(0.5)
        try:
            return self.wait_for(check, what, timeout, stable)
        except StepFailed:
            if not retry:
                raise
            if not _same_screen(before, self.screen()):
                self.log("slow reaction to %s, waiting longer" % (keys,))
                return self.wait_for(check, what, 20.0, stable)
            self.log("no effect from %s, tapping again" % (keys,))
            self.u.tap_keys(keys)
            time.sleep(0.5)
            return self.wait_for(check, what, timeout, stable)

    def capture(self, name, s, masks=(CLOCK,)):
        dump = s.dump(masks)
        os.makedirs(self.capture_dir, exist_ok=True)
        with open(os.path.join(self.capture_dir, name + ".txt"), "w", encoding="utf-8") as f:
            f.write(dump)
        golden = os.path.join(GOLDEN, name + ".txt")
        if self.args.update:
            os.makedirs(GOLDEN, exist_ok=True)
            with open(golden, "w", encoding="utf-8") as f:
                f.write(dump)
            self.log("updated golden %s" % name)
            return
        if not os.path.exists(golden):
            self.fail("%s: no golden (run with --update)" % name)
            return
        with open(golden, encoding="utf-8") as f:
            expected = f.read()
        if expected == dump:
            self.log("ok %s" % name)
        else:
            self.fail("%s differs from the golden:\n%s" % (name, "\n".join(diff(expected, dump))))

    # --- Config files ---------------------------------------------------

    def storages(self):
        names = self.u.list_dir("/") or []
        return [n for n in names if n.lower() in STORAGES]

    def config_files(self, names=CONFIG_FILES):
        """[(storage, file name as listed)] of UBoot64's files on the device."""
        found = []
        for st in self.storages():
            for name in self.u.list_dir("/" + st) or []:
                if name.lower() in names:
                    found.append((st, name))
        return found

    def first_storage(self):
        """The storage UBoot64 creates its files on: SD first, then USB."""
        st = self.storages()
        sd = [n for n in st if n.lower() == "sd"]
        return (sd or st)[0]

    def backup(self):
        manifest = os.path.join(self.backup_dir, "manifest.json")
        if os.path.exists(manifest):
            raise StepFailed("a backup from an interrupted run exists in %s; "
                             "run with --restore first" % self.backup_dir)
        os.makedirs(self.backup_dir, exist_ok=True)
        # Also the backups a conversion keeps (dmbcfg.v3, ...): the
        # conversion steps create and delete files with these names
        files = self.config_files(CONFIG_FILES + CONVERT_BACKUPS + TEMP_FILES)
        for st, name in files:
            data = self.u.read_file("/%s/%s" % (st, name))
            with open(os.path.join(self.backup_dir, "%s_%s" % (st, name)), "wb") as f:
                f.write(data)
            self.log("backed up /%s/%s (%d bytes)" % (st, name, len(data)))
        with open(manifest, "w") as f:
            json.dump([list(x) for x in files], f)
        for st, name in files:
            self.u.delete_file("/%s/%s" % (st, name))

    def restore(self):
        manifest = os.path.join(self.backup_dir, "manifest.json")
        if not os.path.exists(manifest):
            self.log("nothing to restore")
            return
        with open(manifest) as f:
            files = [tuple(x) for x in json.load(f)]
        for st, name in self.config_files(CONFIG_FILES + CONVERT_BACKUPS + TEMP_FILES):
            self.u.delete_file("/%s/%s" % (st, name))
        for st, name in files:
            with open(os.path.join(self.backup_dir, "%s_%s" % (st, name)), "rb") as f:
                data = f.read()
            path = "/%s/%s" % (st, name)
            self.u.write_file(path, data)
            if self.u.read_file(path) != data:
                raise StepFailed("restore of %s did not verify; backup kept in %s" % (path, self.backup_dir))
            self.log("restored %s" % path)
        shutil.rmtree(self.backup_dir)

    def read_config(self):
        files = [(st, n) for st, n in self.config_files() if n.lower() == "dmbcfg.cfg"]
        if not files:
            raise StepFailed("no config file on the device")
        return self.u.read_file("/%s/%s" % files[0])

    # --- Steps ----------------------------------------------------------

    def start(self, until="Make your choice.", row=24):
        # Blank the screen first: run_crt returns before the machine has
        # reset, and text still on screen from the previous start (a menu,
        # a prompt) would be taken for the new one, with keys going to the
        # old instance.
        self.u.write_memory(0x0400, b"\x20" * 1000)
        with open(self.args.crt, "rb") as f:
            self.u.run_crt(f.read())
        return self.wait_text(until, row=row, timeout=40.0)

    def convert_steps(self):
        """Built-in conversion of old config/slot files (GitHub #23):
        declined for v2 (files untouched), then accepted for v1 and v2."""
        st = self.first_storage()

        def put(cfg, slots):
            for _, n in self.config_files():
                self.u.delete_file("/%s/%s" % (st, n))
            self.u.write_file("/%s/DMBCFG.CFG" % st, cfg)
            self.u.write_file("/%s/DMBSLT.CFG" % st, slots)

        def prompt_masks(s):
            # The storage path shifts the rest of its line
            row = next(y for y in range(25) if "have the old format" in s.row(y))
            return [CLOCK, (row, 0, 40)]

        # Declined: exits to BASIC, nothing written
        # (The v2 test config has light blue text, to check that colours
        # carry over: see old_configs.py)
        cfg, slots = old_configs.v2_files()
        put(cfg, slots)
        s = self.start(until="Convert? Y/N", row=None)
        self.capture("convert-v2-prompt", s, prompt_masks(s))
        self.keys_until(["n"], lambda s: s.contains("Not converted."), "'Not converted.'", stable=False)
        if (self.u.read_file("/%s/DMBCFG.CFG" % st) != cfg or self.u.read_file("/%s/DMBSLT.CFG" % st) != slots
                or self.config_files(CONVERT_BACKUPS)):
            self.fail("convert declined: the files were changed")
        else:
            self.log("ok convert declined, files untouched")

        for version, files in ((1, old_configs.v1_files()), (2, old_configs.v2_files()), (3, old_configs.v3_files())):
            cfg, slots = files
            put(cfg, slots)
            s = self.start(until="Convert? Y/N", row=None)
            if version == 1:
                self.capture("convert-v1-prompt", s, prompt_masks(s))
            # Wait for the echoed answer first (PETSCII 'Y' shows as "y" in
            # the lower case character set): until then a lost tap is
            # harmless to repeat
            self.keys_until(["y"], lambda s: s.contains("Convert? Y/N y") or s.contains("Converting."),
                            "the answer Y", timeout=3.0, stable=False)
            s = self.wait_text("Press a key to continue.", timeout=60.0)
            self.capture("convert-v%d-done" % version, s, prompt_masks(s))
            s = self.keys(["space"], "Make your choice.", row=24, timeout=30.0)
            self.capture("menu-converted-v%d" % version, s)
            new_cfg = self.u.read_file("/%s/DMBCFG.CFG" % st)
            new_slots = self.u.read_file("/%s/DMBSLT.CFG" % st)
            problems = old_configs.check_converted(version, new_cfg, new_slots)
            for name, original in (("DMBCFG.V%d" % version, cfg), ("DMBSLT.V%d" % version, slots)):
                if self.u.read_file("/%s/%s" % (st, name)) != original:
                    problems.append("backup %s differs from the original" % name)
            if problems:
                self.fail("convert v%d:\n  %s" % (version, "\n  ".join(problems)))
            else:
                self.log("ok convert v%d: files and backups checked" % version)
            for _, n in self.config_files(CONVERT_BACKUPS):
                self.u.delete_file("/%s/%s" % (st, n))

        # The converted v3 set is in place now: edit its slots, then boot
        self.slot_edit_steps(st)
        self.boot_steps(st)
        self.interrupted_convert_step(st, put)
        self.upgrader_steps(st, put)
        self.file_safety_steps(st, put)
        self.convert_from_backup_step(st, put)
        self.edit_cancel_step(st, put)
        self.crt_step(st, put)
        self.command_step(st, put)
        self.browser_state_step(st, put)

        for _, n in self.config_files() + self.config_files(CONVERT_BACKUPS):
            self.u.delete_file("/%s/%s" % (st, n))

    def slot_file(self, st):
        return self.u.read_file("/%s/DMBSLT.CFG" % st)

    def slot_edit_steps(self, st):
        """F3 on the converted test slots: rename slot 0, make slot 1 the
        default, delete slot 2; F7 saves. Checked in the slot file."""
        before = self.slot_file(st)
        self.keys(["f3"], "Edit/Re-order/Delete", row=1)

        self.keys(["f1"], "Choose menu slot to be renamed.")
        self.keys(["0"], "Are you sure? Y/N")
        self.keys_until(["y"], lambda s: s.contains("Choose name for slot:"), "the name input", stable=False)
        self.u.tap_keys(["inst_del"] * 14 + ["r", "e", "n", "a", "m", "e", "d"])
        time.sleep(1.0)
        s = self.wait_text("renamed", row=24, timeout=10.0)
        self.u.tap_keys(["return"])
        self.wait_for(lambda s: s.contains("Edit/Re-order/Delete", 1) and s.contains("renamed", 3),
                      "the renamed slot", timeout=10.0)

        self.keys([["left_shift", "f5"]], "Pick a slot for default")
        self.keys(["1"], "reu slot [D]", timeout=10.0)

        self.keys(["f5"], "Choose menu slot to be deleted.")
        self.keys(["2"], "Are you sure? Y/N")
        s = self.keys_until(["y"], lambda s: s.contains("Edit/Re-order/Delete", 1) and s.row(5)[5:12] == "<EMPTY>",
                            "slot 2 deleted", timeout=10.0)
        self.capture("edit-after-changes", s)

        s = self.keys(["f7"], "Make your choice.", row=24, timeout=20.0)
        self.capture("menu-after-edit", s)

        after = self.slot_file(st)
        f = old_configs.slot_field
        problems = []
        if f(after, 0, "menu") != b"RENAMED":
            problems.append("slot 0 name %r" % f(after, 0, "menu"))
        for k in ("path", "file", "device"):
            if f(after, 0, k) != f(before, 0, k):
                problems.append("slot 0 %s changed" % k)
        if f(after, 1, "isdefault") != 1 or f(before, 1, "isdefault") != 0:
            problems.append("slot 1 default flag %d" % f(after, 1, "isdefault"))
        slot2 = after[2 * old_configs.CUR_SLOT:3 * old_configs.CUR_SLOT]
        if slot2[0] != old_configs.CFGVERSION or any(slot2[1:]):
            problems.append("slot 2 not an empty slot of format v%d" % old_configs.CFGVERSION)
        if problems:
            self.fail("slot edit: " + "; ".join(problems))
        else:
            self.log("ok slot edit: rename, default, delete saved")

    def boot_steps(self, st):
        """Boot a mount-and-run slot: a D64 with 10 PRINT"E2E BOOT OK" on
        drive A. Drive A's state is restored afterwards."""
        drive = self.u.drives().get("a", {})
        folder = "/%s/E2ETEST" % st
        # (NLST of a missing folder returns an empty list, not an error)
        if any(n.upper() == "E2ETEST" for n in self.u.list_dir("/" + st) or []):
            raise StepFailed("%s already exists; not touching it" % folder)
        self.u.make_dir(folder)
        try:
            self.u.write_file(folder + "/E2E.D64", d64.build("E2E", d64.basic_print_prg("E2E BOOT OK")))
            slots = old_configs.current_slots([{
                "menu": b"E2E BOOT", "file": b"E2E", "device": 8,
                "runboot": EXEC_MOUNT, "command": old_configs.COMMAND_IMGA,
                "image_a_path": ("/%s/E2ETEST/" % st.lower()).encode(),
                "image_a_file": b"E2E.D64", "image_a_id": 8}])
            self.u.delete_file("/%s/DMBSLT.CFG" % st)
            self.u.write_file("/%s/DMBSLT.CFG" % st, slots)
            s = self.start()
            self.browse_step()
            if not s.contains("e2e boot", 3):
                self.fail("boot: slot 0 not in the menu")
                return
            self.boot_slot0()
            self.log("ok boot: mount slot ran its program")
            self.settings_steps(folder)
        finally:
            # First unmount: firmware 3.16 refuses to delete a mounted image
            self.restore_drive("a", drive)
            for name in ("E2E.D64", "E2E.CFG", "E2E.USR"):
                try:
                    self.u.delete_file(folder + "/" + name)
                except Exception:
                    pass
            try:
                self.u.remove_dir(folder)
            except Exception as e:
                self.fail("could not remove %s: %s" % (folder, e))

    def browse_step(self):
        """F1 file browser, UCI mode: walk to E2ETEST, enter it, enter the
        D64 (mounted on drive A, listed in IEC mode), F7 back to the menu.
        The name is in capitals: not recognised as an image before v4.1.0."""
        def selected(s):
            rows = [y for y in range(5, 25) if s.codes[y * 40 + 2] & 0x80]
            return s.row(rows[0])[:22].rstrip() if rows else ""

        s = self.keys(["f1"], "Filebrowser", row=1, timeout=15.0)
        s = self.wait_text("[UCI file system]", row=3, timeout=10.0)
        for _ in range(80):
            if selected(s) == "E2ETEST":
                break
            before = selected(s)
            self.u.tap_keys(["cursor_up_down"])
            time.sleep(0.4)
            s = self.wait_for(lambda t: selected(t) != before, "the selection to move", 5.0, stable=False)
        else:
            raise StepFailed("browser: E2ETEST not found")
        self.keys(["return"], "E2E.D64", timeout=10.0)
        s = self.keys(["return"], "Inside mount", timeout=25.0)
        if s.row(5)[:26].split() != ["1", "e2e", "PRG"]:
            self.fail("browser: D64 listing %r" % s.row(5))
        self.capture("browse-d64", s, [CLOCK, (4, 0, 27)])
        self.keys(["f7"], "Make your choice.", row=24, timeout=15.0)
        self.log("ok browser: folder and D64 entered")

    def boot_slot0(self, watch=None):
        """Boot slot 0 from the menu and wait for its program's output.
        watch: text expected on the boot screen on the way (returns
        whether it was seen)."""
        seen = [False]

        def check(s):
            if watch and s.contains(watch):
                seen[0] = True
            return s.contains("e2e boot ok")

        def booting(s):
            check(s)  # the message can already show while the boot starts
            return not s.contains("Make your choice.", 24)

        self.keys_until(["0"], booting, "the boot", stable=False)
        self.wait_for(check, "the program's output", timeout=30.0, stable=False)
        return seen[0]

    def settings_steps(self, folder):
        """Program settings files (GitHub #22): E2E.CFG next to the slot's
        drive A image is applied at boot, E2E.USR when there is no .cfg, and
        a file with an invalid value shows the firmware's error log. The
        test setting is the (unused) printer's ink density, read back over
        REST and restored afterwards."""
        cat, item = "Printer Settings", "Ink density"
        original = self.u.get_config(cat, item)
        try:
            cases = (
                ("E2E.CFG", b"[Printer Settings]\nInk density=High\n", "High", None),
                ("E2E.USR", b"[Printer Settings]\nInk density=Low\n", "Low", None),
                ("E2E.CFG", b"[Printer Settings]\nInk density=Nonsense\n", "Low", "(1 line skipped)"),
            )
            for name, content, expect, watch in cases:
                for old in ("E2E.CFG", "E2E.USR"):
                    try:
                        self.u.delete_file("%s/%s" % (folder, old))
                    except Exception:
                        pass
                self.u.write_file("%s/%s" % (folder, name), content)
                self.start()
                seen = self.boot_slot0(watch)
                value = self.u.get_config(cat, item)
                if value != expect:
                    self.fail("settings %s: %s is %r, expected %r" % (name, item, value, expect))
                elif watch and not seen:
                    self.fail("settings %s: %r not shown at boot" % (name, watch))
                else:
                    self.log("ok settings %s: %s" % (name, "skipped line reported, nothing changed" if watch else "applied (%s)" % value))
            self.slot_settings_step(folder)
            self.iec_settings_step(folder)
            self.uci_prg_step(folder)

            # Baseline file uboot64/uboot64.cfg on the config's storage,
            # applied at every start (in a folder: the firmware can't load
            # a settings file from the root of a storage device)
            st = folder.strip("/").split("/")[0]
            base = "/%s/UBOOT64" % st
            had_folder = any(n.upper() == "UBOOT64" for n in self.u.list_dir("/" + st) or [])
            if had_folder and any(n.lower() in ("uboot64.cfg", "uboot64.usr") for n in self.u.list_dir(base) or []):
                self.fail("settings: the user has a uboot64/uboot64.cfg; baseline case skipped")
            else:
                try:
                    if not had_folder:
                        self.u.make_dir(base)
                    self.u.write_file(base + "/UBOOT64.CFG", b"[Printer Settings]\nInk density=Squares\n")
                    self.start()
                    value = self.u.get_config(cat, item)
                    if value != "Squares":
                        self.fail("settings uboot64.cfg: %s is %r, expected 'Squares'" % (item, value))
                    else:
                        self.log("ok settings uboot64/uboot64.cfg: applied at start-up")
                finally:
                    self.u.delete_file(base + "/UBOOT64.CFG")
                    if not had_folder:
                        self.u.remove_dir(base)
        finally:
            self.u.set_config(cat, item, original)

    def slot_settings_step(self, folder):
        """The slot's own settings file (format v4, GitHub #22 step 3):
        picked with S in the file browser for slot 0, then applied at boot
        instead of the automatic E2E.CFG next to the image."""
        cat, item = "Printer Settings", "Ink density"
        self.u.write_file(folder + "/E2E.CFG", b"[Printer Settings]\nInk density=High\n")
        self.u.write_file(folder + "/OWN.CFG", b"[Printer Settings]\nInk density=Squares\n")
        try:
            self.start()
            self.keys(["f1"], "Filebrowser", row=1, timeout=15.0)
            self.walk_browser("E2ETEST")
            self.keys(["return"], "E2E.D64", timeout=10.0)
            self.walk_browser("OWN.CFG")
            self.keys(["s"], "Choose slot by pressing key:", timeout=10.0)
            self.keys(["0"], "Edit? Y/N")
            self.keys_until(["y"], lambda s: s.contains("Choose name for slot:"), "the name input", stable=False)
            self.keys(["return"], "Make your choice.", row=24, timeout=20.0)
            got = old_configs.slot_field(self.slot_file(folder.strip("/").split("/")[0]), 0, "settings")
            if not got.lower().endswith(b"/e2etest/own.cfg"):
                self.fail("slot settings: slot 0 has %r" % got)
                return
            self.boot_slot0()
            value = self.u.get_config(cat, item)
            if value != "Squares":
                self.fail("slot settings: %s is %r, expected 'Squares' (OWN.CFG over E2E.CFG)" % (item, value))
            else:
                self.log("ok slot settings: picked with S, applied instead of E2E.CFG")
        finally:
            self.u.delete_file(folder + "/OWN.CFG")
            self.u.delete_file(folder + "/E2E.CFG")

    def iec_settings_step(self, folder):
        """S in IEC mode on the SoftIEC drive (#22): own.cfg (listed as SEQ
        under its full name) and x.usr (listed as "x", type USR) picked for
        slot 0; the stored paths are checked, then a boot applies x.usr.
        Uses the SoftIEC root partition (F8 in F5), so F3 opens the whole
        file system. Skipped when the SoftIEC drive is off."""
        softiec = self.u.softiec_id()
        if not softiec:
            self.log("skip IEC settings: the SoftIEC drive is off")
            return
        header = "[%02d]" % softiec
        st = folder.strip("/").split("/")[0]
        cat, item = "Printer Settings", "Ink density"
        self.u.write_file(folder + "/OWN.CFG", b"[Printer Settings]\nInk density=High\n")
        self.u.write_file(folder + "/X.USR", b"[Printer Settings]\nInk density=Low\n")
        try:
            self.start()
            self.keys(["f5"], "Back to main menu")
            self.keys([["left_shift", "f7"]], "SoftIEC root partition (fw 3.15+): On", retry=False)
            self.keys(["f7"], "Make your choice.", row=24, timeout=15.0)
            results = {}
            for entry, expect in (("own.cfg", b"/e2etest/own.cfg"), ("x", b"/e2etest/x.usr")):
                self.start()  # the browser opens in UCI mode again
                self.keys(["f1"], "Filebrowser", row=1, timeout=15.0)
                self.keys(["f3"], "IEC mode", timeout=20.0)
                # +/- cycles the devices: go to the SoftIEC drive
                for _ in range(25):
                    s = self.screen()
                    if s.row(3).startswith(header):
                        break
                    self.keys_until(["plus"], lambda t, r=s.row(3): t.row(3) != r and t.row(3).startswith("["),
                                    "the next device", timeout=10.0, stable=False)
                else:
                    raise StepFailed("IEC settings: SoftIEC drive %s not reached with +" % header)
                # The drive keeps its partition and directory between starts
                # (and other users change them): select UBoot64's root
                # partition with F4, then go to its root
                if not self.screen().row(3).startswith(header + " uboot"):
                    self.keys([["left_shift", "f3"]], "Partitions", row=3, timeout=10.0)
                    self.walk_browser("uboot")
                    # The header can stay blank here: the drive returns to
                    # the partition's current directory, which an earlier
                    # run may have deleted (E2ETEST); the root fixes that
                    self.keys_until(["return"], lambda t: not t.contains("Partitions", 3),
                                    "the partition change", timeout=10.0, stable=False)
                self.keys_until(["arrow_up"], lambda t: any(self.browser_selected(t) == n for n in (st.lower(), "flash", "temp")),
                                "the root directory", timeout=10.0, stable=False)
                self.walk_browser(st.lower())
                self.enter_dir(st.lower())
                self.walk_browser("e2etest")
                self.enter_dir("e2etest")
                self.walk_browser(entry)
                self.keys(["s"], "Choose slot by pressing key:", timeout=10.0)
                self.keys(["0"], "Edit? Y/N")
                self.keys_until(["y"], lambda s: s.contains("Choose name for slot:"), "the name input", stable=False)
                self.keys(["return"], "Make your choice.", row=24, timeout=20.0)
                got = old_configs.slot_field(self.slot_file(st), 0, "settings")
                results[entry] = got
                self.log("IEC settings: S on %s stored %r" % (entry, got))
                if not got.lower().endswith(expect):
                    self.fail("IEC settings %s: slot 0 has %r, expected ...%r" % (entry, got, expect))
                    return
            self.boot_slot0()
            value = self.u.get_config(cat, item)
            if value != "Low":
                self.fail("IEC settings: %s is %r after boot, expected 'Low' (x.usr)" % (item, value))
            else:
                self.log("ok IEC settings: own.cfg and x.usr picked with S, x.usr applied")
        finally:
            self.u.delete_file(folder + "/OWN.CFG")
            self.u.delete_file(folder + "/X.USR")

    @staticmethod
    def browser_selected(s):
        """Name of the selected browser entry (UCI mode: the name starts the
        row; IEC mode: block count, then the name), "" if none."""
        rows = [y for y in range(5, 24) if s.codes[y * 40 + 2] & 0x80]
        if not rows:
            return ""
        text = s.row(rows[0])[:21].strip().replace("\u251f", "_")  # "_" shows as the left arrow, screen code 31
        first, _, rest = text.partition(" ")
        return rest.strip() if first.isdigit() and rest else text

    def enter_dir(self, name):
        """RETURN on the selected directory `name`; waits for the new listing."""
        self.u.tap_keys(["return"])
        time.sleep(0.5)
        self.wait_for(lambda s: self.browser_selected(s) not in ("", name), "the directory " + name, 10.0, stable=False)

    def uci_prg_step(self, folder):
        """A program from an Ultimate path (UCI mode slot): RETURN on a .prg
        in the browser makes slot 1. The firmware starts it (its boot
        cartridge shows SEARCHING FOR); with a BASIC command in the slot it
        is loaded via the REU. A 40 KB program (copied over UBoot64's own
        RAM) printing a text, and E2EUCI.CFG next to it, applied
        automatically."""
        cat, item = "Printer Settings", "Ink density"
        self.u.write_file(folder + "/E2EUCI.PRG", d64.big_basic_prg("E2E UCI OK", 40000))
        self.u.write_file(folder + "/E2EUCI.CFG", b"[Printer Settings]\nInk density=Squares\n")
        try:
            self.start()
            self.keys(["f1"], "Filebrowser", row=1, timeout=15.0)
            self.walk_browser("E2ETEST")
            self.enter_dir("E2ETEST")
            self.walk_browser("E2EUCI.PRG")
            self.keys(["return"], "Choose slot by pressing key:", timeout=10.0)
            self.keys(["1"], "Choose name for slot:", timeout=10.0)
            self.keys(["return"], "Make your choice.", row=24, timeout=20.0)
            slots = self.slot_file(folder.strip("/").split("/")[0])
            f = old_configs.slot_field
            if f(slots, 1, "file").lower() != b"e2euci.prg" or not (f(slots, 1, "command") & 0x10):
                self.fail("UCI program: slot 1 is %r, command %d" % (f(slots, 1, "file"), f(slots, 1, "command")))
                return
            self.keys_until(["1"], lambda s: not s.contains("Make your choice.", 24), "the boot", stable=False)
            s = self.wait_for(lambda s: s.contains("e2e uci ok"), "the program's output", timeout=60.0, stable=False)
            if not s.contains("searching for"):
                self.fail("UCI program: not started by the firmware, but via the REU")
            value = self.u.get_config(cat, item)
            if value != "Squares":
                self.fail("UCI program: %s is %r, expected 'Squares' (E2EUCI.CFG)" % (item, value))
            else:
                self.log("ok UCI program: 40 KB PRG started by the firmware, its .cfg applied")
            # The same slot with a BASIC command: only the REU way types it
            size, (off, _) = old_configs.CUR_SLOT, old_configs.SLOT["cmd"]
            changed = bytearray(slots)
            changed[size + off:size + off + 11] = b"POKE53280,5"
            self.u.write_file("/%s/DMBSLT.CFG" % folder.strip("/").split("/")[0], bytes(changed))
            self.start()
            self.keys_until(["1"], lambda s: not s.contains("Make your choice.", 24), "the boot", stable=False)
            s = self.wait_for(lambda s: s.contains("e2e uci ok"), "the program's output", timeout=60.0, stable=False)
            if s.contains("searching for") or not s.contains("poke53280,5"):
                self.fail("UCI program: the slot's BASIC command was not run")
            else:
                self.log("ok UCI program: with a BASIC command loaded via the REU")
            # Another settings file of its own: the firmware would apply
            # E2EUCI.CFG over it, so also through the REU
            changed = bytearray(slots)
            off = old_configs.SLOT["settings"][0]
            own = (folder + "/OWN2.CFG").encode()
            changed[size + off:size + off + len(own) + 1] = own + b"\0"
            self.u.write_file(folder + "/OWN2.CFG", b"[Printer Settings]\nInk density=Low\n")
            self.u.write_file("/%s/DMBSLT.CFG" % folder.strip("/").split("/")[0], bytes(changed))
            self.start()
            self.keys_until(["1"], lambda s: not s.contains("Make your choice.", 24), "the boot", stable=False)
            s = self.wait_for(lambda s: s.contains("e2e uci ok"), "the program's output", timeout=60.0, stable=False)
            value = self.u.get_config(cat, item)
            if s.contains("searching for") or value != "Low":
                self.fail("UCI program: own settings file not kept (%s is %r)" % (item, value))
            else:
                self.log("ok UCI program: the slot's own settings file is kept")
        finally:
            self.u.delete_file(folder + "/E2EUCI.PRG")
            self.u.delete_file(folder + "/E2EUCI.CFG")
            if "OWN2.CFG" in self.u.list_dir(folder):
                self.u.delete_file(folder + "/OWN2.CFG")

    def walk_browser(self, name):
        """Move the browser's selection down to the entry `name`. A move is
        a change of the selected row or of its name (two entries can look
        alike when their names are cut off)."""
        selected = self.browser_selected

        def where(s):
            rows = [y for y in range(5, 24) if s.codes[y * 40 + 2] & 0x80]
            return (rows[0] if rows else -1, selected(s))

        def poll(check, what):
            # Characters only, every 0.5 s: long walks otherwise flood the
            # REST interface (it stopped answering once)
            t = time.monotonic()
            while time.monotonic() - t < 5.0:
                scr = self.screen(colours=False)
                if check(scr):
                    return scr
                time.sleep(0.5)
            raise StepFailed("timed out waiting for %s" % what)

        s = poll(lambda t: selected(t) != "", "the listing")
        for _ in range(80):
            if selected(s) == name:
                return s
            before = where(s)
            self.u.tap_keys(["cursor_up_down"])
            time.sleep(0.4)
            s = poll(lambda t: where(t) != before, "the selection to move")
        raise StepFailed("browser: %s not found" % name)

    def restore_drive(self, name, state):
        try:
            if state.get("type"):
                self.u.drive_set_mode(name, state["type"])
            if state.get("image_file"):
                # The REST API reports either path + name, or the full path
                # in image_file with an empty image_path
                image = state["image_file"]
                if state.get("image_path"):
                    image = state["image_path"].rstrip("/") + "/" + image
                self.u.drive_mount(name, image)
            else:
                self.u.drive_remove(name)
        except UltimateError as e:
            self.fail("restoring drive %s (%s): %s" % (name, state, e))

    def interrupted_convert_step(self, st, put):
        """A conversion interrupted after the slot file was written: v1
        config plus an already converted slot file. The slots must be kept
        as they are and not backed up again."""
        cfg, _ = old_configs.v1_files()
        slots = old_configs.converted_test_slots()
        put(cfg, slots)
        self.start(until="Convert? Y/N", row=None)
        self.keys_until(["y"], lambda s: s.contains("Convert? Y/N y") or s.contains("Converting."),
                        "the answer Y", timeout=3.0, stable=False)
        self.wait_text("Press a key to continue.", timeout=60.0)
        problems = old_configs.check_converted(1, self.u.read_file("/%s/DMBCFG.CFG" % st), self.slot_file(st))
        names = [n.upper() for _, n in self.config_files(CONVERT_BACKUPS)]
        if "DMBSLT.V1" in names:
            problems.append("the converted slot file was backed up again")
        if "DMBCFG.V1" not in names:
            problems.append("no config backup")
        if problems:
            self.fail("interrupted convert: " + "; ".join(problems))
        else:
            self.log("ok interrupted convert: slots kept, config converted")
        self.u.tap_keys(["space"])
        for _, n in self.config_files(CONVERT_BACKUPS):
            self.u.delete_file("/%s/%s" % (st, n))

    def upgrader_steps(self, st, put):
        """The standalone upgraders on the same test sets."""
        for version, files, prg in ((1, old_configs.v1_files(), "uboot_upd12.prg"),
                                    (2, old_configs.v2_files(), "uboot_upd23.prg")):
            put(*files)
            self.u.write_memory(0x0400, b"\x20" * 1000)
            with open(os.path.join(REPO, "build", prg), "rb") as f:
                self.u.run_prg(f.read())
            self.wait_text("Update completed.", timeout=60.0, stable=False)
            problems = old_configs.check_converted(version, self.u.read_file("/%s/DMBCFG.CFG" % st), self.slot_file(st))
            if problems:
                self.fail("%s: %s" % (prg, "; ".join(problems)))
            else:
                self.log("ok %s: files checked" % prg)

    def file_safety_steps(self, st, put):
        """The user's config and slot files survive wrong and damaged
        files, keys without a slot and a failed program start."""
        f = old_configs.slot_field
        folder = "/%s/E2ETEST" % st
        cfg4 = bytearray(old_configs.CUR_CONFIG)
        cfg4[:len(old_configs.v3_files()[0])] = old_configs.v3_files()[0]
        cfg4[0] = old_configs.CFGVERSION
        cfg4 = bytes(cfg4)
        slots4 = old_configs.converted_test_slots()

        def unchanged(what, cfg, slots):
            left = self.config_files(CONVERT_BACKUPS + TEMP_FILES)
            if self.u.read_file("/%s/DMBCFG.CFG" % st) != cfg or self.slot_file(st) != slots or left:
                self.fail("%s: the files were changed %s" % (what, left or ""))
            else:
                self.log("ok %s: files unchanged" % what)

        # The upgraders refuse files that aren't theirs
        cfg2, slots2 = old_configs.v2_files()
        for prg, what, cfg, slots in (
                ("uboot_upd12.prg", "current files", cfg4, slots4),
                ("uboot_upd23.prg", "current files", cfg4, slots4),
                ("uboot_upd23.prg", "a short slot file", cfg2, slots2[:20000]),
                ("uboot_upd12.prg", "a short slot file", old_configs.v1_files()[0], old_configs.v1_files()[1][:5000])):
            put(cfg, slots)
            self.u.write_memory(0x0400, b"\x20" * 1000)
            with open(os.path.join(REPO, "build", prg), "rb") as fh:
                self.u.run_prg(fh.read())
            self.wait_text("Nothing was changed.", timeout=60.0, stable=False)
            unchanged("%s on %s" % (prg, what), cfg, slots)

        # A slot file that stops halfway: reported, not read for ever
        put(cfg4, slots4[:20000])
        self.start(until="is incomplete", row=None)
        unchanged("short slot file", cfg4, slots4[:20000])

        # Interrupted between delete and rename: the new files are taken
        for _, n in self.config_files():
            self.u.delete_file("/%s/%s" % (st, n))
        self.u.write_file("/%s/DMBCFG.NEW" % st, cfg4)
        self.u.write_file("/%s/DMBSLT.NEW" % st, slots4)
        self.start()
        unchanged("interrupted save", cfg4, slots4)

        # Slot 0 as v4.0.0 left a deleted slot (format version 0): it used
        # to refuse to start. Slot 3 likewise, but filled again.
        old = bytearray(slots4)
        old[0:old_configs.CUR_SLOT] = bytes(old_configs.CUR_SLOT)
        old[3 * old_configs.CUR_SLOT] = 0
        put(cfg4, bytes(old))
        s = self.start()

        self.log("ok start with a deleted slot 0")

        # I-Z have no slot
        self.keys(["f3"], "Edit/Re-order/Delete", row=1)
        self.keys(["f5"], "Choose menu slot to be deleted.")
        self.u.tap_keys(["i", "z"])
        time.sleep(1.5)
        s = self.screen()
        if s.contains("Slot is already empty") or s.contains("Are you sure?"):
            self.fail("delete accepts a key without a slot")
        else:
            self.log("ok keys I and Z ignored")
        self.keys(["1"], "Are you sure? Y/N")
        self.keys_until(["y"], lambda s: s.contains("Edit/Re-order/Delete", 1), "slot 1 deleted", timeout=10.0)
        self.keys(["f7"], "Make your choice.", row=24, timeout=20.0)
        after = self.slot_file(st)
        versions = [after[i * old_configs.CUR_SLOT] for i in range(old_configs.SLOTS)]
        if len(after) != len(slots4) or set(versions) != {old_configs.CFGVERSION}:
            self.fail("slot versions after an edit: %s (%d bytes)" % (versions, len(after)))
        else:
            self.log("ok format version set in every slot")

        # A slot with a REU image whose program doesn't exist: the image
        # goes over the slots in the REU, the menu must read them again
        if any(n.upper() == "E2ETEST" for n in self.u.list_dir("/" + st) or []):
            raise StepFailed("%s already exists; not touching it" % folder)
        self.u.make_dir(folder)
        try:
            self.u.write_file(folder + "/E2E.REU", b"\x55" * 0x20000)
            path = ("/%s/E2ETEST/" % st.lower()).encode()
            slots = old_configs.current_slots([
                {"menu": b"REU AND NOTHING", "path": path, "file": b"NOTHERE.PRG",
                 "command": old_configs.COMMAND_REU | 0x10, "reu_path": path,
                 "reu_image": b"E2E.REU", "reusize": 0},
                {"menu": b"KEEP ME", "file": b"KEEP", "device": 8},
                {"menu": b"DELETE ME", "file": b"GONE", "device": 8}])
            put(cfg4, slots)
            self.start()
            self.keys_until(["0"], lambda s: s.contains("Program not found"), "the error",
                            timeout=30.0, stable=False)
            self.keys(["space"], "Make your choice.", row=24, timeout=20.0)
            self.keys(["f3"], "Edit/Re-order/Delete", row=1)
            self.keys(["f5"], "Choose menu slot to be deleted.")
            self.keys(["2"], "Are you sure? Y/N")
            self.keys_until(["y"], lambda s: s.contains("Edit/Re-order/Delete", 1), "slot 2 deleted", timeout=10.0)
            self.keys(["f7"], "Make your choice.", row=24, timeout=20.0)
            after = self.slot_file(st)
            size = old_configs.CUR_SLOT
            expected = slots[:2 * size] + bytes([old_configs.CFGVERSION]) + bytes(size - 1) + slots[3 * size:]
            if after != expected:
                self.fail("slots after a failed program start: slot 1 is %r, %d bytes differ"
                          % (f(after, 1, "menu"), sum(a != b for a, b in zip(after, expected))))
            else:
                self.log("ok slots kept after a failed program start with a REU image")
        finally:
            self.u.delete_file(folder + "/E2E.REU")
            self.u.remove_dir(folder)

    def current_config(self):
        cfg = bytearray(old_configs.v3_files()[0])
        cfg[0] = old_configs.CFGVERSION
        return bytes(cfg)

    def make_test_folder(self, st):
        folder = "/%s/E2ETEST" % st
        if any(n.upper() == "E2ETEST" for n in self.u.list_dir("/" + st) or []):
            raise StepFailed("%s already exists; not touching it" % folder)
        self.u.make_dir(folder)
        return folder

    def convert_from_backup_step(self, st, put):
        """A conversion cut off while it wrote the new slot file (#33): the
        slots come from the backup that run had made."""
        cfg, slots = old_configs.v3_files()
        put(cfg, old_configs.converted_test_slots()[:7000])
        self.u.write_file("/%s/DMBSLT.V3" % st, slots)
        self.start(until="Convert? Y/N", row=None)
        self.keys_until(["y"], lambda s: s.contains("Convert? Y/N y") or s.contains("Converting."),
                        "the answer Y", timeout=3.0, stable=False)
        s = self.wait_text("Press a key to continue.", timeout=60.0)
        problems = old_configs.check_converted(3, self.u.read_file("/%s/DMBCFG.CFG" % st), self.slot_file(st))
        if not s.contains("Using the backup of the slot file."):
            problems.append("no message about the backup")
        if self.u.read_file("/%s/DMBSLT.V3" % st) != slots:
            problems.append("the backup was changed")
        self.u.tap_keys(["space"])
        for _, n in self.config_files(CONVERT_BACKUPS):
            self.u.delete_file("/%s/%s" % (st, n))
        if problems:
            self.fail("convert from the backup: " + "; ".join(problems))
        else:
            self.log("ok convert from the backup of an interrupted run")

    def edit_cancel_step(self, st, put):
        """F3: a cancelled re-order undoes only that move (#27), RUN/STOP
        and an empty name leave a slot as it was (#35)."""
        size = old_configs.CUR_SLOT
        slots = old_configs.current_slots(
            [{"menu": n, "file": b"X", "device": 8} for n in (b"FIRST", b"SECOND", b"THIRD", b"FOURTH")])
        put(self.current_config(), slots)
        self.start()
        self.keys(["f3"], "Edit/Re-order/Delete", row=1)
        self.keys(["f5"], "Choose menu slot to be deleted.")
        self.keys(["3"], "Are you sure? Y/N")
        self.keys_until(["y"], lambda s: s.contains("Edit/Re-order/Delete", 1), "slot 3 deleted", timeout=10.0)
        # Move slot 0 down twice, slot 2 up over the edge, cancel both
        for slot, key, row in (("0", "cursor_up_down", 5), ("1", ["left_shift", "cursor_up_down"], 20)):
            self.keys(["f3"], "Choose menu slot to be re-ordered.")
            self.keys([slot], "to cancel.")
            name = {"0": "first", "1": "second"}[slot]
            self.u.tap_keys([key])
            time.sleep(0.8)
            self.u.tap_keys([key])
            self.wait_for(lambda s: s.contains(name, row), "the moved slot", timeout=5.0)
            self.keys(["f7"], "Edit/Re-order/Delete", row=1, timeout=10.0)
        # Rename: RUN/STOP, then an empty name
        for last in ("run_stop", "return"):
            self.keys(["f1"], "Choose menu slot to be renamed.")
            self.keys(["0"], "Are you sure? Y/N")
            self.keys_until(["y"], lambda s: s.contains("Choose name for slot:"), "the name input", stable=False)
            self.u.tap_keys(["inst_del"] * 6)
            time.sleep(0.8)
            self.u.tap_keys([last])
            self.wait_text("Edit/Re-order/Delete", row=1, timeout=10.0)
        self.keys(["f7"], "Make your choice.", row=24, timeout=20.0)
        expected = slots[:3 * size] + bytes([old_configs.CFGVERSION]) + bytes(size - 1) + slots[4 * size:]
        after = self.slot_file(st)
        if after != expected:
            names = [old_configs.slot_field(after, i, "menu") for i in range(5)] + [old_configs.slot_field(after, 17, "menu")]
            self.fail("cancelled edits changed the slots: %s" % names)
        else:
            self.log("ok cancelled re-order, RUN/STOP and an empty name change nothing; the delete is saved")

    def crt_step(self, st, put):
        """A cartridge file as a slot (#26): RETURN on a .crt in the browser
        (a name longer than a slot holds, with characters a URL must
        escape), started by the firmware; then a damaged and a missing file."""
        f = old_configs.slot_field
        folder = self.make_test_folder(st)
        name = "E2E CART +&# WITH A NAME THAT IS LONGER THAN FIFTY CHARACTERS.CRT"
        try:
            self.u.write_file(folder + "/" + name, crt.text_cartridge(b"E2E CRT OK"))
            put(self.current_config(), old_configs.current_slots([]))
            self.start()
            self.keys(["f1"], "Filebrowser", row=1, timeout=15.0)
            self.walk_browser("E2ETEST")
            self.enter_dir("E2ETEST")
            self.keys_until(["return"], lambda s: s.contains("Choose slot by pressing key:"), "the slot choice",
                            timeout=10.0)
            self.keys(["1"], "Choose name for slot:", timeout=10.0)
            self.keys(["return"], "Make your choice.", row=24, timeout=20.0)
            slots = self.slot_file(st)
            if f(slots, 1, "command") != 0x20 or f(slots, 1, "file") != (name[:45] + "*.CRT").encode():
                self.fail("cartridge: slot 1 is %r, command %d" % (f(slots, 1, "file"), f(slots, 1, "command")))
                return
            self.keys_until(["1"], lambda s: s.contains("e2e crt ok"), "the cartridge", timeout=30.0, stable=False)
            self.log("ok cartridge: started from its slot")
            for what, text in (("damaged", "This is not a cartridge file."), ("missing", "Cartridge file not found.")):
                self.u.delete_file(folder + "/" + name)
                if what == "damaged":
                    self.u.write_file(folder + "/" + name, b"NO CARTRIDGE" * 1000)
                self.start()
                self.keys_until(["1"], lambda s: s.contains(text), "the error for a %s file" % what,
                                timeout=30.0, stable=False)
                self.keys(["space"], "Make your choice.", row=24, timeout=20.0)
                self.log("ok cartridge: %s file reported, back in the menu" % what)
            # A type the firmware doesn't know: refused after it has already
            # written over UBoot64's ROM, so a message and BASIC
            self.u.write_file(folder + "/" + name, crt.text_cartridge(b"E2E CRT OK", 250))
            self.start()
            self.keys_until(["1"], lambda s: s.contains("The cartridge type isn't supported"), "the error for an unknown type",
                            timeout=30.0, stable=False)
            self.keys_until(["space"], lambda s: s.contains("basic bytes free"), "BASIC", timeout=15.0, stable=False)
            self.log("ok cartridge: unknown type reported, then BASIC")
            if self.slot_file(st) != slots:
                self.fail("cartridge: the slot file changed")
        finally:
            for n in self.u.list_dir(folder) or []:
                self.u.delete_file(folder + "/" + n)
            self.u.remove_dir(folder)

    def uci_prg_only_step(self, st, put):
        """uci_prg_step() for --only (the full run has its own folder)."""
        folder = self.make_test_folder(st)
        try:
            put(self.current_config(), old_configs.current_slots([]))
            self.uci_prg_step(folder)
        finally:
            self.u.remove_dir(folder)

    def command_step(self, st, put):
        """A slot's BASIC command runs, and then its program: from a disk
        image on drive A and from an Ultimate path (through the REU)."""
        folder = self.make_test_folder(st)
        drive = self.u.drives().get("a", {})
        try:
            self.u.write_file(folder + "/E2E.D64", d64.build("E2E", d64.basic_print_prg("E2E BOOT OK")))
            self.u.write_file(folder + "/E2EUCI.PRG", d64.basic_print_prg("E2E UCI OK"))
            path = (folder + "/").encode()
            for what, text, slot in (
                    ("drive", "e2e boot ok", {"file": b"E2E", "runboot": EXEC_MOUNT, "device": 8,
                                              "command": old_configs.COMMAND_IMGA,
                                              "image_a_path": path, "image_a_file": b"E2E.D64", "image_a_id": 8}),
                    ("Ultimate path", "e2e uci ok", {"file": b"E2EUCI.PRG", "path": path, "command": 0x10})):
                slot.update(menu=b"COMMAND", cmd=b"POKE53280,5")
                put(self.current_config(), old_configs.current_slots([slot]))
                self.start()
                self.keys_until(["0"], lambda s: not s.contains("Make your choice.", 24), "the boot", stable=False)
                s = self.wait_for(lambda s: s.contains(text), "the program's output", timeout=30.0, stable=False)
                if not s.contains("poke53280,5") or self.u.read_memory(0xD020, 1)[0] & 15 != 5:
                    self.fail("command (%s): not run" % what)
                else:
                    self.log("ok command (%s): run before the program" % what)
        finally:
            self.restore_drive("a", drive)
            for n in self.u.list_dir(folder) or []:
                self.u.delete_file(folder + "/" + n)
            self.u.remove_dir(folder)

    def browser_state_step(self, st, put):
        """The browser after a failed mount (#31), and folders in UCI mode
        after the partition list (#28)."""
        folder = self.make_test_folder(st)
        drive = self.u.drives().get("a", {})
        try:
            self.u.write_file(folder + "/GONE.D64", bytes(174848))
            put(self.current_config(), old_configs.current_slots([]))
            self.start()
            self.keys(["f1"], "Filebrowser", row=1, timeout=15.0)
            if self.u.softiec_id():
                self.keys(["f3"], "IEC mode", timeout=20.0)
                time.sleep(2.0)
                self.keys_until([F4], lambda s: s.contains("Partitions", 3) or s.contains("No partitions on"),
                                "the partition list", timeout=15.0)
                if self.screen().contains("No partitions on"):
                    self.u.tap_keys(["space"])
                    time.sleep(1.0)
                self.keys(["f3"], "[UCI file system]", row=3, timeout=15.0)
            self.walk_browser("E2ETEST")
            self.enter_dir("E2ETEST")
            self.log("ok browser: a folder opens after the partition list")
            # The firmware mounts even a file that is no image, so the file
            # goes away after it is listed
            self.walk_browser("GONE.D64")
            self.u.delete_file(folder + "/GONE.D64")
            self.keys(["return"], "Mounting failed.", timeout=15.0)
            self.keys(["space"], "[UCI file system]", row=3, timeout=10.0)
            self.log("ok browser: failed mount reported")
        finally:
            self.restore_drive("a", drive)
            for n in self.u.list_dir(folder) or []:
                self.u.delete_file(folder + "/" + n)
            self.u.remove_dir(folder)

    def ntp_step(self, st, put):
        """Time from an NTP server at start-up. Only with --only: it needs
        internet access, and it sets the Ultimate's clock (to this
        computer's time zone)."""
        cfg = bytearray(self.current_config())
        cfg[1] = 1   # timeon
        cfg[2:82] = b"POOL.NTP.ORG".ljust(80, b"\0")
        cfg[83:87] = struct.pack("<l", time.localtime().tm_gmtoff)
        cfg[87] = 2  # show messages + wait
        put(bytes(cfg), old_configs.current_slots([]))
        s = self.start(until="RTC clock set to", row=None)
        rows = [s.row(y).rstrip() for y in range(25)]
        self.log("NTP: " + " / ".join(r for r in rows if r)[-400:])
        shown = next(r for r in rows if "RTC clock set to" in r).split("set to ")[1]
        digits = [int(x) for x in re.findall(r"\d+", shown)]
        off = abs(time.mktime(tuple(digits[:6]) + (0, 0, -1)) - time.time())
        if off > 90:
            self.fail("NTP: the clock shows %s, %d s off" % (shown, off))
        else:
            self.log("ok NTP: clock set to %s" % shown)

    def run_only(self, names):
        """--only: single steps, after a first start without files."""
        st = self.first_storage()

        def put(cfg, slots):
            for _, n in self.config_files():
                self.u.delete_file("/%s/%s" % (st, n))
            self.u.write_file("/%s/DMBCFG.CFG" % st, cfg)
            self.u.write_file("/%s/DMBSLT.CFG" % st, slots)

        for name in names.split(","):
            getattr(self, name)(st, put)

    def run_steps(self):
        # First start: no config or slot files, so defaults are written.
        s = self.start()
        self.capture("menu-empty", s)
        # The FTP listing can lag behind the files UBoot64 just wrote.
        for _ in range(10):
            files = sorted(n.lower() for _, n in self.config_files())
            if files == sorted(CONFIG_FILES):
                break
            time.sleep(1.0)
        else:
            self.fail("first start wrote %s, expected %s" % (files, list(CONFIG_FILES)))

        # F2: splash screen (bitmap), any key, then the info screen.
        self.keys_until([F2], lambda s: not s.contains("Make your choice.", 24), "the splash screen")
        time.sleep(1.0)
        s = self.keys(["space"], "Press a key to continue.")
        version_row = next(y for y in range(25) if s.row(y).startswith("Version: "))
        hardware_row = next(y for y in range(25) if s.row(y).startswith("Hardware: "))
        product = s.row(hardware_row)[10:].rstrip()
        if product.lower() != self.product.lower():
            self.fail("info: hardware %r, the REST API says %r" % (product, self.product))
        self.capture("info", s, [CLOCK, (version_row, 9, 40), (hardware_row, 10, 40)])
        self.keys(["space"], "Make your choice.", row=24)

        # F3 with no slots, and back without changes.
        s = self.keys(["f3"], "Edit/Re-order/Delete", row=1)
        self.capture("edit-empty", s)
        self.keys(["f7"], "Make your choice.", row=24)

        # F5: configuration screen with the defaults.
        s = self.keys(["f5"], "Back to main menu")
        self.capture("config-defaults", s)

        # F4 cycles the auto-boot timeout; F7 saves the config.
        before = self.read_config()
        s = self.keys([F4], "Auto-boot timeout: ", retry=False)
        s = self.wait_for(lambda s: not s.contains("Auto-boot timeout: Off"), "a changed timeout", 5.0)
        # C switches the program settings files off (GitHub #22)
        s = self.keys(["c"], "Program .cfg files (fw 3.15+): Off", retry=False)
        self.capture("config-timeout", s)
        self.keys(["f7"], "Make your choice.", row=24, timeout=15.0)
        after = self.read_config()
        if before[CFG_TIMEOUTIDX] != 0 or after[CFG_TIMEOUTIDX] != 1:
            self.fail("timeoutidx in the config file: %d before, %d after (expected 0, 1)"
                      % (before[CFG_TIMEOUTIDX], after[CFG_TIMEOUTIDX]))
        elif len(after) <= CFG_APPLY_CFG or before[CFG_APPLY_CFG] != 1 or after[CFG_APPLY_CFG] != 0:
            self.fail("apply_cfg in the config file: expected 1 before, 0 after")
        else:
            self.log("ok config file saved (timeoutidx 1, apply_cfg 0)")

        # Second start reads the saved config: same configuration screen.
        self.start()
        s = self.keys(["f5"], "Back to main menu")
        self.capture("config-timeout", s)
        self.keys(["f7"], "Make your choice.", row=24)

        self.convert_steps()

        # The conversion steps end in an upgrader: start UBoot64 again
        # (no files on the device now, so with defaults)
        self.start()

        # F7 on the main menu quits to BASIC (fc3_exit(): BASIC start
        # screen). The kernal's upper case PETSCII letters are screen
        # codes 1-26, shown as a-z by screen.py.
        self.keys(["f7"], "basic bytes free", timeout=10.0, stable=False)
        self.log("ok quit to BASIC")

    def run(self):
        info = self.u.info()
        self.product = info.get("product", "")
        self.log("%s, firmware %s" % (info.get("product"), info.get("firmware_version")))
        if self.args.restore:
            self.restore()
            return
        self.backup()
        try:
            if self.args.only:
                self.run_only(self.args.only)
            else:
                self.run_steps()
        except (StepFailed, UltimateError) as e:
            self.fail(str(e))
        except Exception as e:  # a bug in a step: report it, still restore
            self.fail("%s: %s" % (type(e).__name__, e))
        finally:
            try:
                self.restore()
            except (StepFailed, UltimateError) as e:
                self.fail("RESTORE FAILED: %s" % e)
            try:
                self.u.reset()
            except UltimateError:
                pass


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--device", action="append", required=True, help="Ultimate host name or IP (repeatable)")
    p.add_argument("--crt", default=os.path.join(REPO, "build", "uboot64.crt"))
    p.add_argument("--update", action="store_true", help="write the captures as the new goldens")
    p.add_argument("--restore", action="store_true", help="only restore the backup of an interrupted run")
    p.add_argument("--only", help="only these steps (method names, comma separated), e.g. crt_step,edit_cancel_step")
    p.add_argument("--password", default=os.environ.get("ULTIMATE_PASSWORD"))
    args = p.parse_args()

    failed = []
    for host in args.device:
        run = DeviceRun(host, args)
        try:
            run.run()
        except (StepFailed, UltimateError) as e:
            run.fail(str(e))
        if run.failures:
            failed.append(host)

    print()
    for host in args.device:
        print("%-20s %s" % (host, "FAIL" if host in failed else "ok"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

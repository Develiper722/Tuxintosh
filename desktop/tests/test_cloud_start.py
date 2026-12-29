# SPDX-License-Identifier: GPL-3.0-or-later
"""The only roots passed to selected_events are private temporary copies."""
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import cloud_start as m


class Overlay(unittest.TestCase):
    def setUp(self):
        if not hasattr(type(self), 'source'):
            raise unittest.SkipTest("Pass the firmware System/Library path")
        work = TemporaryDirectory(dir=Path(__file__).resolve().parent)
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.lib = self.root / "System/Library"
        self.baseline = {}
        for k, pins in m._PINS.items():
            original = k + ".orig" if k == m._CACHE else k.replace("LaunchAgents/", "LaunchAgents.orig/")
            for path in (k, original):
                temp = self.lib / path
                temp.parent.mkdir(parents=True, exist_ok=True)
                temp.write_bytes((self.source / path).read_bytes())
                os.setxattr(temp, "user.idroid.fixture", b"offline\x00")
                temp.chmod(0o444)
            self.baseline[k] = m._read(self.lib / k, pins[0])[3]

    def restored(self):
        for k, pins in m._PINS.items():
            self.assertEqual(self.baseline[k], m._read(self.lib / k, pins[0])[3])
        self.assertFalse(list(self.lib.rglob(".*")))

    def test_active_then_original(self):
        with m.selected_events(self.root) as ok:
            self.assertTrue(ok)
            for k, pins in m._PINS.items():
                _, st, attrs, _ = m._read(self.lib / k, pins[1])
                self.assertEqual(st.st_mode & 0o777, 0o444)
                self.assertEqual(attrs["user.idroid.fixture"], b"offline\x00")
        self.restored()

    def test_immutable_stock_link_only(self):
        name="com.apple.iCloudUserNotifications.plist"
        os.link(self.lib/"LaunchAgents.orig"/name,self.lib/"stock-copy")
        with m.selected_events(self.root) as ok:
            self.assertTrue(ok)
        self.restored()
        os.link(self.lib/"LaunchAgents"/name,self.lib/"active-copy")
        with m.selected_events(self.root) as ok:
            self.assertFalse(ok)
        self.assertTrue((self.lib/"active-copy").samefile(self.lib/"LaunchAgents"/name))
        (self.lib/"active-copy").unlink()
        self.restored()

    def test_callback_exception(self):
        with self.assertRaises(KeyError):
            with m.selected_events(self.root) as ok:
                self.assertTrue(ok)
                raise KeyError()
        self.restored()

    def test_external_change(self):
        victim = self.lib / m._CACHE
        with self.assertRaises(RuntimeError):
            with m.selected_events(self.root) as ok:
                self.assertTrue(ok)
                victim.chmod(0o644)
                victim.write_bytes(b"external")
        self.assertEqual(victim.read_bytes(), b"external")
        self.assertEqual(1, len(list(victim.parent.glob(".tux-events-v1-*"))))
        for k, pins in m._PINS.items():
            if k != m._CACHE:
                self.assertEqual(self.baseline[k], m._read(self.lib / k, pins[0])[3])

    def test_external_deletion(self):
        victim = self.lib / m._CACHE
        with self.assertRaises(RuntimeError):
            with m.selected_events(self.root) as ok:
                self.assertTrue(ok)
                victim.unlink()
        self.assertFalse(victim.exists())
        self.assertEqual(1, len(list(victim.parent.glob(".tux-events-v1-*"))))

    def test_external_replacement_same_bytes(self):
        victim = self.lib / m._CACHE
        with self.assertRaises(RuntimeError):
            with m.selected_events(self.root) as ok:
                self.assertTrue(ok)
                repl = self.lib / "different"
                repl.write_bytes(victim.read_bytes())
                repl.chmod(0o444)
                inode = repl.stat().st_ino
                repl.replace(victim)
        self.assertEqual(victim.stat().st_ino, inode)
        self.assertEqual(1, len(list(victim.parent.glob(".tux-events-v1-*"))))

    def test_mismatch(self):
        p = self.lib / m._CACHE
        p.chmod(0o644)
        p.write_bytes(b"changed")
        with m.selected_events(self.root) as ok:
            self.assertFalse(ok)
        self.assertEqual(p.read_bytes(), b"changed")
        self.assertFalse(list(self.lib.rglob(".*")))

    def test_next_boot_recovery(self):
        current, new = m._prepare(self.lib)
        k = next(iter(new))
        m._stage(self.lib / k, m._PINS[k], current[k], new[k])
        with m.selected_events(self.root) as ok:
            self.assertTrue(ok)
        self.restored()

    def test_partial_swap(self):
        count = 0
        real = m._move
        def fail(src, dst):
            nonlocal count
            count += 1
            if count == 6:
                raise OSError("simulated i/o fault")
            real(src, dst)
        with mock.patch.object(m, "_move", fail):
            with m.selected_events(self.root) as ok:
                self.assertFalse(ok)
        self.restored()


if __name__ == "__main__":
    Overlay.source = Path(sys.argv[1])
    unittest.main(argv=["test_cloud_start"],verbosity=2)

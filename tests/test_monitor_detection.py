#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic monitor-detection and EDID checks. Never touch live X11 or sysfs."""
import importlib.machinery
import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[1]


def load_module(name, path):
    loader = importlib.machinery.SourceFileLoader(name, str(path))
    spec = importlib.util.spec_from_loader(name, loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


inventory = load_module("pc_inventory", ROOT / "scripts" / "pc-inventory.py")
launcher = load_module("tuxintosh_launch", ROOT / "scripts" / "tuxintosh-launch")


def make_edid(vendor=0x09AF, product=0xA107, model="B160UAN07.K"):
    data = bytearray(128)
    data[0:8] = bytes.fromhex("00ffffffffffff00")
    data[8:10] = vendor.to_bytes(2, "big")
    data[10:12] = product.to_bytes(2, "little")
    raw_model = model.encode("ascii")[:13]
    padded = raw_model + (b"\n" if len(raw_model) < 13 else b"")
    padded = padded.ljust(13, b" ")
    data[54:59] = bytes.fromhex("000000fc00")
    data[59:72] = padded
    data[127] = (-sum(data[:127])) % 256
    return bytes(data)


def add_connector(drm, name, status="connected", enabled="enabled", edid=None):
    connector = drm / name
    connector.mkdir(parents=True, exist_ok=True)
    if status is not None:
        (connector / "status").write_text(status + "\n")
    if enabled is not None:
        (connector / "enabled").write_text(enabled + "\n")
    if edid is not None:
        (connector / "edid").write_bytes(edid)
    return connector


class FakeX11:
    def __init__(self, x=100, y=100, display=1, pointer_ok=1):
        def query_pointer(disp, root, win, child, rx, ry, local_x, local_y, mask):
            rx._obj.value = x
            ry._obj.value = y
            return pointer_ok

        self.XOpenDisplay = Mock(return_value=display)
        self.XDefaultRootWindow = Mock(return_value=42)
        self.XQueryPointer = Mock(side_effect=query_pointer)
        self.XCloseDisplay = Mock()


class TestPanelIdentity(unittest.TestCase):
    def test_edp_dp_and_hdmi_matching(self):
        with tempfile.TemporaryDirectory() as tmp:
            drm = Path(tmp)
            add_connector(drm, "card1-eDP-1", edid=make_edid(0x09AF, 0xA107, "B160UAN07.K"))
            add_connector(drm, "card0-DP-2", edid=make_edid(0x1E6D, 0x5B7F, "LG ULTRAGEAR"))
            add_connector(drm, "card0-HDMI-A-1", edid=make_edid(0x10AC, 0xD0B1, "DELL U2720Q"))
            # Disconnected connector with empty EDID on another card must not block matching.
            add_connector(drm, "card0-eDP-1", status="disconnected", enabled="disabled", edid=b"")

            self.assertEqual(inventory.panel_identity("eDP-1", drm), f"{0x09AF},{0xA107},B160UAN07.K")
            self.assertEqual(inventory.panel_identity("DP-2", drm), f"{0x1E6D},{0x5B7F},LG ULTRAGEAR")
            self.assertEqual(inventory.panel_identity("HDMI-1", drm), f"{0x10AC},{0xD0B1},DELL U2720Q")

    def test_non_matching_connector_names_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            drm = Path(tmp)
            edid = make_edid(0x09AF, 0xA107, "TestPanel")
            for name in ("card0-VGA-1", "card0-LVDS-1", "card0-DVI-D-1", "card1-Writeback-1",
                         "card0-eDP-A-1", "card0-HDMI-A-1", "card1-eDP-1"):
                add_connector(drm, name, edid=edid)

            for monitor in (None, "", "VGA-1", "LVDS-1", "DVI-D-1", "Writeback-1",
                            "EDP-1", "eDP-", "eDP-A-1", "HDMI-A-1", "../eDP-1", "eDP-1/.."):
                self.assertIsNone(inventory.panel_identity(monitor, drm), monitor)

    def test_ambiguous_edp_returns_none(self):
        with tempfile.TemporaryDirectory() as tmp:
            drm = Path(tmp)
            add_connector(drm, "card0-eDP-1", edid=make_edid(0x09AF, 0x1111, "Panel A"))
            add_connector(drm, "card1-eDP-1", edid=make_edid(0x09AF, 0x2222, "Panel B"))
            self.assertIsNone(inventory.panel_identity("eDP-1", drm))


class TestLaunchMonitor(unittest.TestCase):
    def test_xrandr_success_keeps_existing_behavior(self):
        rows = (
            "Monitors: 2\n"
            " 0: +*DP-1 1920/527x1080/296+0+0  DP-1\n"
            " 1: +DP-2 2560/597x1440/336+1920+0  DP-2\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            drm = Path(tmp)
            add_connector(drm, "card1-eDP-1", status="connected", enabled="enabled")
            fake_x11 = FakeX11(x=2000, y=500)
            with patch.object(launcher.c, "CDLL", return_value=fake_x11), \
                    patch.object(launcher.subprocess, "check_output", return_value=rows):
                self.assertEqual(launcher.launch_monitor(drm), "DP-2")
                fake_x11.XCloseDisplay.assert_called_once()

            outside_x11 = FakeX11(x=9999, y=9999)
            with patch.object(launcher.c, "CDLL", return_value=outside_x11), \
                    patch.object(launcher.subprocess, "check_output", return_value=rows):
                self.assertIsNone(launcher.launch_monitor(drm))
                outside_x11.XCloseDisplay.assert_called_once()

    def test_missing_xrandr_falls_back_to_single_drm_edp(self):
        with tempfile.TemporaryDirectory() as tmp:
            drm = Path(tmp)
            (drm / "version").write_text("drm 1.1.0\n")
            (drm / "card0").mkdir()
            add_connector(drm, "card0-DP-9", status="disconnected", enabled="disabled")
            add_connector(drm, "card0-eDP-2", status="connected", enabled="disabled")
            add_connector(drm, "card1-Writeback-1", status="unknown", enabled="disabled")
            add_connector(drm, "card1-eDP-1", status="connected", enabled="enabled")

            fake_x11 = FakeX11()
            with patch.object(launcher.c, "CDLL", return_value=fake_x11), \
                    patch.object(launcher.subprocess, "check_output", side_effect=FileNotFoundError):
                self.assertEqual(launcher.launch_monitor(drm), "eDP-1")
                fake_x11.XCloseDisplay.assert_called_once()

    def test_failing_xrandr_falls_back_to_drm_and_normalizes_hdmi(self):
        with tempfile.TemporaryDirectory() as tmp:
            drm = Path(tmp)
            add_connector(drm, "card0-HDMI-A-1", status="connected", enabled="enabled",
                          edid=make_edid(0x10AC, 0xD0B1, "DELL U2720Q"))
            fake_x11 = FakeX11()
            error = subprocess.CalledProcessError(1, ["/usr/bin/xrandr", "--listactivemonitors"])
            with patch.object(launcher.c, "CDLL", return_value=fake_x11), \
                    patch.object(launcher.subprocess, "check_output", side_effect=error):
                monitor = launcher.launch_monitor(drm)
            fake_x11.XCloseDisplay.assert_called_once()
            self.assertEqual(monitor, "HDMI-1")
            self.assertEqual(inventory.panel_identity(monitor, drm), f"{0x10AC},{0xD0B1},DELL U2720Q")

    def test_missing_xrandr_ambiguous_or_missing_drm_returns_none(self):
        with tempfile.TemporaryDirectory() as tmp:
            drm = Path(tmp)
            add_connector(drm, "card1-eDP-1", status="connected", enabled="enabled")
            add_connector(drm, "card0-DP-1", status="connected", enabled="enabled")
            fake_x11 = FakeX11()
            with patch.object(launcher.c, "CDLL", return_value=fake_x11), \
                    patch.object(launcher.subprocess, "check_output", side_effect=FileNotFoundError):
                self.assertIsNone(launcher.launch_monitor(drm))
            fake_x11.XCloseDisplay.assert_called_once()

            empty = Path(tmp) / "empty"
            empty.mkdir()
            add_connector(empty, "card1-eDP-1", status="disconnected", enabled="disabled")
            fake_x11 = FakeX11()
            with patch.object(launcher.c, "CDLL", return_value=fake_x11), \
                    patch.object(launcher.subprocess, "check_output", side_effect=FileNotFoundError):
                self.assertIsNone(launcher.launch_monitor(empty))
            fake_x11.XCloseDisplay.assert_called_once()

            missing = Path(tmp) / "does-not-exist"
            fake_x11 = FakeX11()
            with patch.object(launcher.c, "CDLL", return_value=fake_x11), \
                    patch.object(launcher.subprocess, "check_output", side_effect=FileNotFoundError):
                self.assertIsNone(launcher.launch_monitor(missing))
            fake_x11.XCloseDisplay.assert_called_once()


if __name__ == "__main__":
    unittest.main()

# SPDX-License-Identifier: GPL-3.0-or-later
"""Read only the indicated firmware plists. All synthetic mutations stay in memory."""

import argparse
import copy
from pathlib import Path
import plistlib
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from cloud_events import build, build_agents, changed_agents

PREFIX = "/System/Library/LaunchAgents/"
CDP = PREFIX + "com.apple.cdpd.plist"
MEDIA = PREFIX + "com.apple.amsaccountsd.plist"
CLOUD = PREFIX + "com.apple.cloudd.plist"
DIST = "com.apple.distnoted.matching"
NOTICE = "com.apple.notifyd.matching"
AUTH = "com.apple.authkit.user-info-changed"
UI = "com.apple.usernotificationcenter.matching"
EXPECTED = {
    "com.apple.cdpd.plist": {(DIST, AUTH), (NOTICE, "com.apple.security.octagon.trust-status-change")},
    "com.apple.accountsd.plist": {(UI, "NewAccountNotification")},
    "com.apple.appleaccounttransparencyd.plist": {("com.apple.accounts.changes", "AppleAccountTransparencyChanges")},
    "com.apple.iCloudUserNotifications.plist": {(UI, "iCloudUserNotification")},
    "com.apple.icloudwebd.plist": {(NOTICE, "com.apple.authkit.shared-key-change")},
    "com.apple.FileProvider.plist": {("com.apple.fsevents.matching", "com.apple.bird.fsevents")},
}


def blob(data):
    return plistlib.dumps(data, fmt=plistlib.FMT_BINARY, sort_keys=False)


class Events(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not hasattr(cls, "library"):
            raise unittest.SkipTest("Pass a firmware System/Library directory to this script")
        lib = cls.library
        cls.cache = (lib / "xpc/launchd.plist").read_bytes()
        cls.original = (lib / "xpc/launchd.plist.orig").read_bytes()
        # Recreate the pre-patch fixture even after a successful install.
        cls.disk = {name: (lib / "LaunchAgents" / name).read_bytes() for name in EXPECTED}
        cls.stock_disk = {name: (lib / "LaunchAgents.orig" / name).read_bytes() for name in EXPECTED}
        cls.real_output = build(cls.cache, cls.original)
        cls.real_disk = build_agents(cls.cache, cls.original, cls.disk, cls.stock_disk)
        cls.base = plistlib.loads(cls.cache)
        cls.orig = plistlib.loads(cls.original)["LaunchDaemons"]
        for name in EXPECTED:
            job = cls.base["LaunchDaemons"][PREFIX + name]
            job.pop("LaunchEvents", None)
            cls.disk[name] = plistlib.dumps(job, sort_keys=False)
        cls.before = blob(cls.base)
        cls.after = build(cls.before, cls.original)

    def mutate(self, change):
        doc = copy.deepcopy(self.base)
        change(doc["LaunchDaemons"])
        return blob(doc)

    def test_actual_cache_disk_and_second_pass(self):
        result = plistlib.loads(self.real_output)["LaunchDaemons"]
        self.assertEqual(set(changed_agents(self.cache, self.real_output)), set(self.real_disk))
        for name, data in self.real_disk.items():
            self.assertEqual(plistlib.loads(data), result[PREFIX + name])
        self.assertEqual(build(self.real_output, self.original), self.real_output)
        self.assertEqual(build_agents(self.real_output, self.original, {}, {}), {})

    def test_every_field_except_seven_entries_unchanged(self):
        self.assertEqual(set(changed_agents(self.before, self.after)), set(EXPECTED))
        patched = plistlib.loads(self.after)
        for name, pairs in EXPECTED.items():
            path = PREFIX + name
            additions = patched["LaunchDaemons"][path].pop("LaunchEvents")
            self.assertEqual({(g, k) for g in additions for k in additions[g]}, pairs)
            for group, key in pairs:
                self.assertEqual(additions[group][key], self.orig[path]["LaunchEvents"][group][key])
        self.assertTrue(patched == self.base)
        self.assertNotIn(MEDIA, patched["LaunchDaemons"])

    def test_disk_formats_and_missing_inputs(self):
        name = "com.apple.cdpd.plist"
        disk = dict(self.disk)
        disk[name] = blob(plistlib.loads(disk[name]))
        new = build_agents(self.before, self.original, disk, self.stock_disk)
        for n, data in new.items():
            self.assertEqual(data[:8], disk[n][:8])
        with self.assertRaises(ValueError):
            build_agents(self.before, self.original, {}, self.stock_disk)
        with self.assertRaises(ValueError):
            build_agents(self.before, self.original, disk, self.disk)
        with self.assertRaises(ValueError):
            build_agents(self.before, self.original, self.stock_disk, self.stock_disk)

    def test_missing_jobs_remain_missing(self):
        data = self.mutate(lambda jobs: jobs.pop(CDP))
        self.assertNotIn(CDP, plistlib.loads(build(data, self.original))["LaunchDaemons"])

    def test_reject_nonstock_or_foreign_firmware(self):
        with self.assertRaises(ValueError):
            build(self.before, self.original[:-1])
        altered = copy.deepcopy(self.base)
        altered["SystemLibraryTreeState"] = {}
        with self.assertRaises(ValueError):
            build(blob(altered), self.original)

    def test_reject_changed_agent_and_overlap(self):
        for field in (
                {"Label": "other"}, {"Disabled": True}, {"ProgramArguments": ["/other"]},
                {"MachServices": {"com.apple.cdp.daemon": 1}}, {"RunAtLoad": True},
                {"LaunchEvents": {DIST: {AUTH: {"Name": "wrong"}}}},
                {"LaunchEvents": {DIST: 5}}):
            with self.subTest(field=next(iter(field))), self.assertRaises(ValueError):
                build(self.mutate(lambda jobs: jobs[CDP].update(field)), self.original)
        with self.assertRaises(ValueError):
            build(self.mutate(lambda j: j.update({PREFIX + "other.plist": {
                "Label": "other", "MachServices": {"com.apple.cdp.daemon": True}}})), self.original)

    def test_preserve_unrelated_events_existing_groups_and_shared_dict(self):
        def alias(jobs):
            shared = {DIST: {"example": {"Name": "example"}}}
            jobs[CDP]["LaunchEvents"] = shared
            jobs[PREFIX + "other.plist"] = {"Label": "other", "LaunchEvents": shared}
        data = self.mutate(alias)
        actual = plistlib.loads(build(data, self.original))["LaunchDaemons"]
        self.assertIn(AUTH, actual[CDP]["LaunchEvents"][DIST])
        self.assertIn("example", actual[CDP]["LaunchEvents"][DIST])
        self.assertEqual(actual[PREFIX + "other.plist"]["LaunchEvents"],
                         {DIST: {"example": {"Name": "example"}}})

    def test_cloud_and_optional_media_preserve_boot_suppression(self):
        def staged(jobs):
            jobs[MEDIA] = copy.deepcopy(self.orig[MEDIA])
            del jobs[MEDIA]["RunAtLoad"], jobs[MEDIA]["LaunchEvents"], jobs[CLOUD]["LaunchEvents"]
        result = plistlib.loads(build(self.mutate(staged), self.original))["LaunchDaemons"]
        self.assertNotIn("RunAtLoad", result[MEDIA])
        self.assertEqual(set(result[MEDIA]["LaunchEvents"][NOTICE]), {
            "com.apple.AppleMediaServices.activeicloudaccountchanged",
            "com.apple.StoreServices.SSAccountStore.activeaccountchanged",
        })
        self.assertEqual(result[CLOUD]["LaunchEvents"], self.orig[CLOUD]["LaunchEvents"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("library", type=Path)
    Events.library = parser.parse_args().library
    unittest.main(argv=["test_cloud_events"], verbosity=2)

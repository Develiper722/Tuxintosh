# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline preparation of selected GUI LaunchEvents. No filesystem or session I/O."""

import hashlib
import plistlib
from collections.abc import Mapping


# Reviewed unmodified launchd.plist.orig from the Intel 26.7.3 firmware.
# Re-review the Apple definitions before accepting a different firmware cache.
_ORIGINAL = "ef428082d73a6c1174d13750d34dac504574b2acaf8c7339fd94f83d62637ce1"
_PREFIX = "/System/Library/LaunchAgents/"
_DIST = "com.apple.distnoted.matching"
_NOTIFY = "com.apple.notifyd.matching"
_UI = "com.apple.usernotificationcenter.matching"

# Names only. Every payload below comes from the pinned firmware. Never add
# missing jobs, system-domain definitions, lock/unlock triggers or timers.
_EVENTS = {
    "com.apple.cdpd.plist": (
        (_DIST, "com.apple.authkit.user-info-changed"),
        (_NOTIFY, "com.apple.security.octagon.trust-status-change"),
    ),
    "com.apple.accountsd.plist": ((_UI, "NewAccountNotification"),),
    "com.apple.appleaccounttransparencyd.plist": (
        ("com.apple.accounts.changes", "AppleAccountTransparencyChanges"),
    ),
    "com.apple.iCloudUserNotifications.plist": ((_UI, "iCloudUserNotification"),),
    "com.apple.icloudwebd.plist": ((_NOTIFY, "com.apple.authkit.shared-key-change"),),
    "com.apple.FileProvider.plist": (
        ("com.apple.fsevents.matching", "com.apple.bird.fsevents"),
    ),
    # These are already present in the cloud-enabled profile or registered
    # separately at first use. Leave absent services absent.
    "com.apple.cloudd.plist": (
        (_DIST, "com.apple.cdp.manatee-availability"),
        (_DIST, "com.apple.cdp.manatee-availability-changed"),
    ),
    "com.apple.amsaccountsd.plist": (
        (_NOTIFY, "com.apple.AppleMediaServices.activeicloudaccountchanged"),
        (_NOTIFY, "com.apple.StoreServices.SSAccountStore.activeaccountchanged"),
    ),
}


def _require(condition, message):
    if not condition:
        raise ValueError(message)


def _load(data):
    try:
        obj = plistlib.loads(data)
    except (plistlib.InvalidFileException, ValueError, TypeError, OverflowError) as exc:
        raise ValueError("Invalid launch property list") from exc
    _require(isinstance(obj, dict), "Expected a dictionary")
    return obj


def _cache(data):
    _require(data.startswith(b"bplist00"), "Expected a binary launch cache")
    obj = _load(data)
    _require(isinstance(obj.get("LaunchDaemons"), dict), "Missing launch jobs")
    return obj


def _same(a, b):
    # Python's ordinary equality treats True and 1 as equal. A Mach service,
    # event option or disabled flag must preserve its plist type.
    return (plistlib.dumps(a, fmt=plistlib.FMT_BINARY) ==
            plistlib.dumps(b, fmt=plistlib.FMT_BINARY))


def _patch(job, stock, name):
    # Compare even the launch restrictions and service dictionaries. The only
    # startup field stripped from these particular jobs is Media's RunAtLoad.
    expected = stock.copy()
    source = expected.pop("LaunchEvents")
    if name == "com.apple.amsaccountsd.plist":
        expected.pop("RunAtLoad")
    _require(isinstance(job, dict), f"Invalid agent {name}")
    updated = job.copy()
    events = updated.pop("LaunchEvents", {})
    _require(_same(updated, expected), f"Definition differs from firmware for {name}")
    _require(isinstance(events, dict), f"Invalid LaunchEvents for {name}")
    # Copy on write. Binary plists may share a dictionary between distinct jobs.
    events = events.copy()
    for group, key in _EVENTS[name]:
        definition = source[group][key]
        members = events.get(group, {})
        _require(isinstance(members, dict), f"Invalid {group} in {name}")
        if key in members:
            _require(_same(members[key], definition), f"Conflicting event in {name}")
        else:
            events[group] = {**members, key: definition}
    updated["LaunchEvents"] = events
    return updated


def _prepare(cache, original):
    _require(hashlib.sha256(original).hexdigest() == _ORIGINAL,
             "Unreviewed Intel launch cache original")
    current, stock = _cache(cache), _cache(original)
    for key in ("VersionNumber", "SystemLibraryTreeState"):
        _require(current.get(key) == stock[key], "Different firmware in launch cache")
    jobs, originals = current["LaunchDaemons"], stock["LaunchDaemons"]
    result = jobs.copy()
    changed = {}
    for name in _EVENTS:
        path = _PREFIX + name
        if path not in jobs:
            continue
        model = originals[path]
        candidate = _patch(jobs[path], model, name)
        if candidate == jobs[path]:
            continue
        for other_path, other in jobs.items():
            if other_path == path or not other_path.startswith(_PREFIX):
                continue
            _require(other.get("Label") != model["Label"] and not
                     model["MachServices"].keys() & other.get("MachServices", {}).keys(),
                     f"Overlapping GUI provider for {name}")
        result[path] = candidate
        changed[name] = (jobs[path], model, candidate)
    current["LaunchDaemons"] = result
    return current, changed


def build(cache: bytes, original: bytes) -> bytes:
    """Return a complete binary cache, returning the input verbatim if unchanged."""
    current, changed = _prepare(cache, original)
    if not changed:
        return cache
    return plistlib.dumps(current, fmt=plistlib.FMT_BINARY, sort_keys=False)


def changed_agents(before: bytes, after: bytes) -> tuple[str, ...]:
    """Return basenames of the GUI agents changed by build()."""
    old, new = (_cache(data)["LaunchDaemons"] for data in (before, after))
    return tuple(name for name in _EVENTS if old.get(_PREFIX + name) != new.get(_PREFIX + name))


def build_agents(cache: bytes, original: bytes, disk: Mapping[str, bytes],
                 stock_disk: Mapping[str, bytes]) -> dict[str, bytes]:
    """Verify matching active and original files and return only changed disk jobs.

    Pass the same BEFORE cache as to build(). Both mappings use basenames.
    Abort the whole update on any mismatch. Never touch LaunchAgents.orig.
    """
    _, changed = _prepare(cache, original)
    output = {}
    for name, (before, model, after) in changed.items():
        _require(name in disk and name in stock_disk, f"Missing disk agent {name}")
        _require(_same(_load(stock_disk[name]), model), f"Stock disk mismatch for {name}")
        _require(_same(_load(disk[name]), before), f"Active disk mismatch for {name}")
        fmt = plistlib.FMT_BINARY if disk[name].startswith(b"bplist00") else plistlib.FMT_XML
        output[name] = plistlib.dumps(after, fmt=fmt, sort_keys=False)
    return output

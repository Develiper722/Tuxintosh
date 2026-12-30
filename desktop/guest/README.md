# Finder, Spotlight and account helpers

The Mac UI uses Apple's Spotlight panel and Finder. These guest components work with the host's filtered Linux volume, file action service and search feed. They target the Intel guest's standard `darwin` user, UID 501.

| Component | Purpose |
| --- | --- |
| `LinuxFiles.app` | Adds Finder Services for opening a terminal, copying a Linux path and inspecting files. Checks that targets belong to `/Volumes/Linux`. Shows the Linux indexing switch beside Spotlight. |
| `LinuxFinder.appex` | Bundled Finder Sync extension. Its direct menu may require approval or fail to appear. Use Finder's Services submenu when available. |
| `TuxIndex.app` | Maintains separate Mac and Linux Core Spotlight records. Handles opening and revealing eligible results. |
| `AccountEvents` | Registers the native account and catalog services for a GUI login and retries on relevant app activations. |
| `TuxMetadata` | Answers a subset of metadata queries for Spotlight, Finder and `mdfind` through the agent. Uses the guest's MetadataUtilities framework. |
| Disk image helpers | The optional [disk opener](../../guest/disk-opener/) supplies the Finder app and read-only command-line client. The installer expects both in the driver directory when enabled. |
| `TuxRealtimeVideo.dylib` | Retries a failed low-latency H.264 encoder request for the Mac Discord renderer and Skydive. |
| `TuxLauncherGL.dylib` | Lets the Minecraft launcher read a real OpenGL version when its first pixel format is unavailable. |

## Build and registration

Run from the repository root. Use an Apple SDK with Intel support, its SDK settings and framework stubs, Clang and an LLVM Mach-O linker. Set `LD64` to the linker if it isn't in `$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin` or on PATH. Use a dedicated build directory.

```sh
export MACSDK=/path/to/MacOSX.sdk
desktop/guest/build "$PWD/build/metal/driver"
```

To install or repair these components independently, stop the desktop first. Back up the guest before upgrading it. The guest must already have been prepared by `fwprep`.

```sh
data="${XDG_DATA_HOME:-$HOME/.local/share}"
root="$data/Tuxintosh/root"
if [ ! -d "$root" ] && [ -d "$data/Apfelkern/root" ]; then root="$data/Apfelkern/root"; fi
desktop/guest/install.py --root "$root" \
    --driver "$PWD/build/metal/driver"
```

The installer derives a job cache from the active guest cache and leaves the firmware backup untouched. It refuses to replace an existing metadata service or unknown files in a target bundle. Updates go through staged copies with rollback on errors. Re-running against an unchanged installation leaves the files in place. If a later firmware preparation regenerates the job cache, repeat registration after preparation.

The Linux application manager generates the login script that registers the Finder components and starts TuxIndex. This installer does not manage login preferences or Finder favorites. To pin Linux, open `/Volumes` in Finder and drag Linux to Favorites.

## Real-time H.264

On Intel guests, a working screen preview can still lead to a stalled video stream. Discord can capture 30 frames each second and then fail to create its VideoToolbox encoder with `-12902`. A switch to VP8 can cost frames on a busy screen when the available upload rate falls.

The kernel selects the packaged video helper for the Discord renderer in `/Applications/Discord.app` and its versioned per-user installation under `Library/Application Support/discord/app-MAJOR.MINOR.PATCH`. The browser, updater, generic helper and other applications keep their existing encoder selection. The helper also supports Skydive.

Apple gets the original request first. The scoped helper retries H.264 setup on errors -12902 and -12903 when the app requests low-latency rate control. The retry removes that unsupported option. Explicit encoder selection and hardware requirements stay intact.

* Software retries still flush accepted frames. When Discord leaves a duration blank, the retry uses the expected frame rate if available. Supplied durations and presentation timestamps remain intact.
* Hardware retries retain normal frame scheduling. Forcing a flush after each frame made every picture a keyframe in the NVIDIA test. For a frame exceeding the 3,600 macroblock limit of H.264 level 3.1, the retry maps a High or Baseline 3.1 request to the same profile with automatic level selection. A receiver limited to level 3.1 can still require a smaller picture.

### Intel hardware video

During setup, `fwprep metal` verifies the bundled Metal driver and seeds the guest AppleGVA preference only when absent. The kernel requires the supported bundle files, the exact generated preference and a live host with compatible H.264 encode and decode capabilities. A custom vendor driver, an edited preference or an incompatible host leaves software playback available. To opt out for a boot, set `TUX_NATIVE_H264=0` in the launcher environment. This uses the existing system driver and never rewrites global preferences.

For host tests run `tests/check-dual.sh` and `tests/check-h264.sh`. Test the installed runtime with hardware-required encode **and** decode, inspect frame contents, then check the GPU service for completed NVENC writes and NVDEC output. A listed codec alone can be misleading. The test machine used an RTX 2070. Other hardware remains unverified.

Local WebRTC peers exchanged moving 1080p video. Startup loss and occasional stalls remain. Check actual viewer frame rate, sound, packet loss and available upload bandwidth during a live share. The helper leaves network routing, bitrate, resolution, frame rate and screen permissions to the app and system.

## Apple Account support

The guest installer compares the Intel launch cache with Apple’s preserved job definitions. It derives on-demand copies for Identity Services, IMCore and Apple Media Services under `/Library/Application Support/Apfelkern/AccountJobs`. These jobs stay out of the global launch cache. The desktop helper registers the services for the current GUI login. It also registers Commerce and Apple Media engagement when the two original job files match the reviewed Tahoe definitions. All five remain under launchd’s control. The helper retries when an account client opens and asks launchd to start both catalog components when the App Store activates. Existing services keep running.

For the reviewed Intel Tahoe 26.7.3 desktop, the launcher restores seven native event subscriptions across six agents for account changes, notifications and Drive. It checks the original and active files before the Mac boots and restores the previous versions after shutdown. It skips the change if the firmware differs. If a file changed during the session, it preserves both versions for review. See [cloud_start.py](../cloud_start.py) and [cloud_events.py](../cloud_events.py). No replacement account identity, password or account token is supplied.

The file-event bridge watches the Mac user's CloudStorage and Mobile Documents subtrees with a limited watch budget. It ignores unrelated Library subfolders. A signed-out machine can test local changes. Sign-in, sync between devices and App Store downloads require separate verification.

To test against the matching prepared firmware, run these from the repository root. The checks read the system job definitions. They use memory and temporary copies for edits and recovery tests.

```sh
data="${XDG_DATA_HOME:-$HOME/.local/share}"
root="$data/Tuxintosh/root"
if [ ! -d "$root" ] && [ -d "$data/Apfelkern/root" ]; then root="$data/Apfelkern/root"; fi
library="$root/System/Library"
python3 -IB desktop/tests/test_cloud_events.py "$library"
python3 -IB desktop/tests/test_cloud_start.py "$library"
```

Older firmware preparation removes five additional jobs used by Apple Account, iCloud Drive, CloudKit and push notifications. To restore these jobs from your own Intel firmware, finish all other guest installation steps first. Keep the desktop closed and use the firmware tool built by the base build.

```sh
data="${XDG_DATA_HOME:-$HOME/.local/share}"
root="$data/Tuxintosh/root"
if [ ! -d "$root" ] && [ -d "$data/Apfelkern/root" ]; then root="$data/Apfelkern/root"; fi
build/host/fwprep intel-cloud-jobs -root "$root" -apply
```

Keep the sibling directory `root.icloud-backup` with that guest. To undo only this five-job update, run `build/host/fwprep intel-cloud-jobs -root "$root" -rollback` before making further launch-cache changes. The command checks the backup and refuses to overwrite later edits. It can also take an explicit `-backup DIR` outside the guest on the same filesystem. Use the same location for both operations.

## Brave and ChatGPT startup

On some Intel Tahoe 26.7.3 installations, the per-user CryptoTokenKit agent (`ctkd`) repeatedly exits. Apps such as Brave and ChatGPT can wait for a synchronous reply while starting their token watchers. Check the guest launchd log for repeated failures of `user/501/com.apple.ctkd`. If only that job fails, close the Mac desktop and try one boot from the repository root with the [desktop components](../../README.md#build-and-install) installed.

```sh
TUX_CTK_MODE=system ./scripts/tuxintosh-launch
```

The launcher checks the agent, system daemon and launch cache against the tested definitions. On a match it temporarily disables the per-user agent so the system service handles token requests. It restores the agent after shutdown and checks for an interrupted restore at the next boot. It leaves the system daemon, keychains and browser profile alone.

If `system/com.apple.ctkd` also repeatedly crashes after Identity Services starts, launchd can delay each retry by 20 minutes. We reproduced this in an offline guest when a Secure Enclave request reached unsupported hardware. For machines with this failure, try one boot with the token endpoint unavailable.

```sh
TUX_CTK_MODE=unavailable ./scripts/tuxintosh-launch
```

This mode also omits `com.apple.ctkd.token-client` from the system daemon's service list and launch cache for that boot. The two slot services stay registered. **Apps cannot use CryptoTokenKit tokens in this mode.** The guest reports the missing service to callers. No keys or credentials are created by the workaround. Keep the default if you need smart cards or token-based authentication.

To keep either setting for the app and login session, write `system` or `unavailable` on one line in `build/metal/bin/ctkd-mode`. For example, run `printf 'unavailable\n' > build/metal/bin/ctkd-mode` in your own build. Remove that file to return to the default, or set `TUX_CTK_MODE=normal` for one boot.

The startup check covers a native token watcher and a local page with a clean browser profile. A tab that hangs after the browser opens may have a separate cause.

## App installation and launcher compatibility

Finder records the Mac login as the owner of files and directories extracted from a disk image. The owner follows the app into `/Applications`, where launchers and updaters may need to replace files. Opening a previously cached image creates a fresh extraction alongside the old one. Existing apps, edited folders and symbolic link targets remain unchanged. For a legacy installation with an unwritable executable, quit the app and install a fresh copy from its official image after backing up the old bundle.

The Intel launcher at `/Applications/Minecraft.app/Contents/MacOS/launcher` requests an accelerated OpenGL context while collecting startup information. If AppKit rejects that request, the optional driver retries an offline-capable core profile without requiring acceleration. An Apple software renderer can then answer the query. The driver preserves successful requests and never supplies a synthetic version. The desktop sync installs it alongside the other guest drivers. The kernel checks the packaged copy and the guest file before selecting it for the launcher. The driver clears its selection before helpers or Java start.

The offline smoke test checks for a visible launcher window. It does not cover sign-in, downloads or in-game rendering.

## Search scope

The Mac scan covers Applications, System Applications and the current user's Applications, Desktop, Documents and Downloads. It limits a pass to 40,000 entries, 2,048 directories and 14 levels. The host sends eligible Linux records in batches with up to 4,096 UTF-8 bytes of text per document. Turning Linux indexing off removes its donated items. Registered Linux apps are separate LaunchServices applications.

Queries support a subset of filename, text and scope predicates. Changes can require a new query. To recover from stale result selection after a handoff, the agent can request a restart of the hidden Spotlight UI. It checks process identity and window visibility first.

## Offline checks

```sh
python3 -B desktop/guest/test_install.py
mkdir -p build/tests
clang -std=c11 -Wall -Wextra -Werror desktop/guest/spotlight/RulesTest.c -o build/tests/feed-rules
build/tests/feed-rules
```

The installer tests use synthetic files in temporary directories. They check registration, conflict handling, repeat installation, upgrades and rollback. The C checks cover projected paths, search preferences and feed cursors. These tests do not start macOS or establish end-to-end search behavior.

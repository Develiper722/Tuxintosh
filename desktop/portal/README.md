# Linux application windows

Each application gets a private Wayland display. The compositor maps its top-level surfaces to independent AppKit windows, with separate routes for transient windows, popups, focus, resizing and fullscreen. The application still runs on Linux. The bridge requests native title bars where the client supports server-side decoration. Some applications draw controls inside their content.

## Build

Run `scripts/build-desktop.sh` to install the portal alongside the launcher. To rebuild just this component from the repository root, use the same `MACSDK` and `ANDROID_NDK` settings as the main build.

```sh
desktop/portal/build "$PWD/build/metal/bin/linux-portal"
desktop/portal/tests/wayland
desktop/portal/tests/xgrab
desktop/portal/tests/sdl-mouse
desktop/portal/tests/media-runtime
```

The build needs a C++20 compiler, pkg-config, Wayland client and server headers, wayland-scanner, wayland-protocols with stable linux-dmabuf, xkbcommon, libdrm, Vulkan and Qt 6 Wayland Compositor. Install matching Qt Core, Gui and Wayland private headers as well. The AppKit host needs Clang, Python 3, a macOS SDK and ld64.lld. Set `LD64` to use a specific linker. The build checks the NDK first and otherwise uses the linker on PATH.

For X11 applications, install Xwayland 23.1 or newer, XCB and xcb-util-cursor development files. Building the helper also requires curl, tar, patch, sha256sum, Clang and Cargo. The build downloads the [xwayland-satellite 0.8.2 source](https://github.com/Supreeeme/xwayland-satellite/tree/v0.8.2), checks its SHA-256 digest and builds against its Cargo.lock. Set `SATELLITE_ARCHIVE` to supply a local copy of the same archive. The cache defaults to `build/portal` and can be moved with `PORTAL_BUILD_DIR`.

The [satellite patch](satellite-output-focus.patch) is under the upstream MPL 2.0 license. It allows the Qt compositor’s xdg_wm_base version 1 and permits keyboard focus when an older Wayland output lacks a name. It includes tests for unnamed outputs, focus before an output enter event and the xdg-output name fallback. Older shell versions have limited popup repositioning. The build installs the upstream license beside the executable.

## Offscreen GPU check

From the repository root, compile the standalone DMA-BUF test. Choose an accessible render node and set its matching vendor to `amd` or `nvidia`.

```sh
mkdir -p build
c++ -std=c++20 -O1 $(pkg-config --cflags libdrm vulkan) \
  desktop/portal/tests/gpu-roundtrip.cpp -o build/gpu-roundtrip $(pkg-config --libs vulkan)
TUX_GPU_VENDOR=amd TUXINTOSH_RENDER_NODE=/dev/dri/renderD128 build/gpu-roundtrip
```

The test compares a synthetic image byte for byte after direct and staged transfers on each eligible single-plane modifier. It needs no Mac session or physical display. Test full window presentation separately.

## Rendering and input

Native Wayland clients negotiate a seat up to version 5 on Qt 6.4, so programs such as Electron receive the end of each mouse wheel update. The packaged Xwayland satellite retains its version 4 adapter. A client must reconnect to renegotiate its seat. Reopen existing Linux windows after upgrading.

Focus changes release abandoned drags and reconcile button and modifier state. The bridge checks its event pipe when reconnecting and drains queued fallback events before resuming direct delivery.

* The broker and compositor share the Metal host's NVIDIA or AMD RADV render node. To request a particular node, set `TUXINTOSH_RENDER_NODE` to its DRM device path. For 32-bit games on distributions with separate Vulkan manifests, install the matching i686 driver package alongside the x86-64 driver.
* Eligible single-plane DMA-BUF frames stay alive until the receiver finishes a GPU transfer. AppKit presents the resulting Metal texture. Other supported layouts use GPU staging, with up to three frames per surface and 256 MiB total per broker. Shared-memory clients can supply pixels without DMA-BUF.
* Relative mouse input needs a focused window, a pointer lock or confinement request, and active input capture. Losing focus or missing a heartbeat releases capture.
* A confirmed camera lock hides the macOS pointer. In a confined menu the native pointer follows the game's clipped coordinates. An explicit invisible cursor lets a game draw its own. Releasing the lock, switching apps or closing the window restores normal cursor handling. A stale portal loses its cursor lease after one second. This uses Wayland pointer signals, including those translated from X11. A game that never signals a mode change may need separate handling.
* A focused Linux app can exchange UTF-8 text, PNG images and local file selections with the Mac pasteboard through Command-C, Command-X and Command-V. In terminals use Command-Shift-C and Command-Shift-V. Long selections use 4 KiB packets, bounded by 8 MiB for text, 64 MiB for PNG and 1 MiB for file URLs. Lost focus cancels pending transfers. These app gestures are independent of the desktop clipboard setting.

The offscreen Wayland check uses synthetic windows, shared memory, a simulated handoff and a private clipboard. It checks window relationships, server decorations, focus, input, cancellation, clipboard transfer, fullscreen and teardown. It does not exercise physical input, GPU presentation or the running macOS session.

The Wayland fixture also exercises confinement to a rectangle, overlapping views, click and wheel delivery during capture, and focus changes with a button held. The X11 fixture needs Xwayland and the X11, Xi and Xfixes development packages. It opens a disposable X server and checks that five independent camera movements reach the application before the next click or wheel event. This covers the frame boundaries Satellite supplies when adapting a version 4 Wayland seat to version 5. Both test commands accept a directory containing the built helpers as their first argument.

## Surface delivery

After the first GPU buffer has been negotiated, the compositor can submit another DMA-BUF as soon as the Wayland commit finishes. Synchronized child surfaces finish their state changes before submission. The output clock uses a monotonic timer at the advertised refresh rate, with a Qt timer fallback. It sends one callback batch after a stall. A single mapped shared-memory window can also publish early while its size and crop are stable. Parent and child window updates stay on the output clock. Bursts are coalesced so a busy client cannot enqueue unlimited redraws. Packed shared-memory buffers can skip a temporary allocation. AppKit can copy an uncropped, already premultiplied BGRA buffer directly into its drawable. The texture sampling pass still handles crop and alpha adjustments. Neither path requires a video encoder.

AppKit watches for completed frame metadata appearing in the app’s private surface directory. The refresh timer remains available for dropped notifications, clipboard work and incomplete frames. Each surface submits one frame at a time. A worker waits for Metal while the main thread handles pointer and window events. If several frames arrive during the wait, the renderer reads the newest one when it can reuse the upload buffer. If a GPU command fails, the app requests a fresh copy of the current frame once. The compositor ignores stale requests and shared-memory frames.

For shared-memory windows, the reader can fill an existing shared Metal buffer directly when the width is a multiple of 64 pixels. The previous upload must have finished and the size must match. For other widths of at least 384 pixels, a vectored read fills the visible part of each padded Metal row in batches of up to 128 rows. The reader checks the frame description again before submission. New windows, resizes and narrower windows with padded rows use a temporary buffer. The same fallback handles drivers that reject a direct read into mapped memory. This change leaves DMA-BUF imports alone.

A new pointer constraint is checked after the current group of Wayland requests. A short series of retries allows for capture negotiation before returning to the normal heartbeat. Movement after an idle period can wake a pending request. Input still requires host confirmation for the focused surface.

On a shared local filesystem, the compositor records the regular file’s inode as a decimal string in the optional `shm_inode` field. The Mac reader checks the open descriptor before reading pixels, including on a fallback reopen. If a newer pixel file has already arrived but its description is still pending, the reader waits for a matching pair. Older publishers without this field retain the previous checks. The token assumes atomic replacement of files in the same directory. It does not identify copies on other filesystems.

The [frame scheduling check](tests/frame-coalescing.m) holds a simulated Metal command until the main queue responds. It checks frame replacement, failure recovery and a late completion after the window has closed. Build it on macOS from this directory with the same SDK as SurfaceHost.

```sh
clang -fobjc-arc -fblocks -fno-modules tests/frame-coalescing.m -o frame-check \
  -framework AppKit -framework Foundation -framework CoreFoundation -framework ImageIO \
  -framework QuartzCore -framework Metal -framework CoreGraphics -framework CoreAudio
./frame-check
```

The [shared-memory upload check](tests/shm-staging.m) simulates Metal storage and interrupts reads to check that a partial or obsolete frame cannot reach submission. Keep assertions enabled.

```sh
clang -fobjc-arc -fblocks -fno-modules tests/shm-staging.m -o shm-check \
  -framework AppKit -framework Foundation -framework CoreFoundation -framework ImageIO \
  -framework QuartzCore -framework Metal -framework CoreGraphics -framework CoreAudio
./shm-check
```

## Audio and screen sharing

When the launcher offers an app-specific output, the process that owns the Mac windows plays that app's audio through Tuxintosh Speakers. All windows of one application share its audio. Closing the last window of a tray application keeps that output alive. The shared dialogs process never opens it. TuxBridge continues to observe master volume and handle the shared route. Older launchers can omit the app output.

The launcher must create a fresh private `audio/` directory under the app's portal for each new owner. Use mode 0700 and guest owner 501 for the directory, a single-link 0600 `playback` FIFO and a single-link 0600 regular `active` file owned by guest 501. Publish `active` last with the exact Mac PID and newline sent in the start request. Wait for the atomically published 0600 file `playback-ready` containing `v1` and a newline before sending interleaved 48 kHz stereo float PCM. Select only one output route. If readiness fails, retain the existing fallback.

The reader checks the directory, request, FIFO and default speaker while active. On normal quit it withdraws its readiness, stops playback and closes its descriptors off the UI thread. An unresponsive audio service gets a bounded grace period. If the owner changes or crashes, the launcher must stop the writer, retire the entire directory including its readiness file and never hand the old FIFO to another process. The [mock playback test](../tests/playback.c) exercises this protocol without connecting to an audio service.

The app launcher keeps each private Wayland display and looks up the user's existing PulseAudio and PipeWire sockets directly. This avoids passing a symlink as the PulseAudio runtime directory. Explicit server settings take priority. The application and the Linux desktop picker still control access to the selected audio and video sources.

Install the GStreamer 1.0 development headers before running the portal build to include the optional Serein compatibility plugin. On Ubuntu the development package is `libgstreamer1.0-dev`. Only a bridged launch with the desktop ID `cz.viceverse.serein` receives the plugin directory and tracer setting. The helper disables the PipeWire source buffer pool when the application supplies a portal file descriptor, a numeric target and its screen-share keepalive setting. This can add a copy during sharing. Regular app presentation is unaffected. Set `TUX_SEREIN_PORTAL=0` on the Tuxintosh launcher to turn off this workaround. There is no global GStreamer installation or permission change.

## Testing mouse capture

The SDL2 tester needs the SDL2 development headers and the X11 test dependencies. It launches a new client on each private Wayland and X11 display. The fixture checks individual relative movements before any other input, scroll during and after a lock, right click, and repeated focus changes. It also sends an expired movement while the app is unfocused and checks that restoring focus introduces no camera jump. All test input goes to disposable sockets. The tester has no access to the current display through its launch environment.

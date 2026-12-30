# Graphics

The macOS guest submits Metal work through Reims. The Linux GPU service translates it for Vulkan. The display window presents completed frames through Qt and OpenGL. The supported accelerated configuration currently uses NVIDIA. See the [build instructions](../README.md) for the complete driver and host build.

## Texture levels

For ordinary isotropic color samplers with nearest mip filtering, a clamp exactly halfway between two levels selects the lower one on the Apple reference. Vulkan devices can round the other way. The translator moves a bound in the tie interval to a value that selects the intended level. It leaves the space between bounds to the device. Linear mip filtering, integer textures, comparisons and anisotropic sampling keep their existing behavior.

The clamp fix retired six NVIDIA exceptions across two texture tests. The RTX 2070 matched both recordings. A native Metal probe on the single-display launcher also passed 1,344 reference samples and 336 additional boundary and control checks. Border filtering and some other texture cases still show numerical differences. Rebuild the GPU library and compiler together. The pipeline cache version changed to prevent reuse of old compiled sampler state.

## Native glass

For a diagnostic run, set `TUX_REFRESH_BACKDROPS=1` in the Linux environment of the accelerated launcher before booting macOS. This asks WindowServer to redraw the background sampled through native glass. It leaves explicit Core Animation settings in place. The setting applies to the compositor only and requires the accelerated glass path. To restore normal caching, unset the variable and restart the Mac.

Compare the same movement behind a glass panel using a small update and a full redraw. Keep screen position, window focus, scale and refresh rate fixed. Check the colors after motion stops as well as frame delivery during movement. A full redraw is a consistency check on this system. A comparison against Apple hardware is a separate test.

Run `bash tests/check-dual.sh` from the project root to check compositor selection, override precedence and single and dual display behavior. These checks do not start a macOS session.

In a controlled two-window test, refreshing backdrops eliminated stale pixels at four window positions. A separate 1080p launcher test moved a patterned background under regular and clear glass. At a 72 Hz target the window presented 71.2 fresh frames per second with caching and 71.5 with refresh, averaged over two runs each. WindowServer used about 24% and 33% of a single logical CPU respectively. The setting stays optional because of that extra work. This test does not predict frame rates in games.

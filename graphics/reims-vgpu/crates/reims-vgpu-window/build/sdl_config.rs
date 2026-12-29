//! Checks that the SDL3 built from source by `sdl3-sys` on Linux includes every video driver and
//! feature `reims-vgpu-window` relies on (`build.rs`).

use std::ffi::OsStr;
use std::path::{Path, PathBuf};

/// One SDL3 build-configuration macro required on Linux.
pub struct Piece {
    /// Macro expected as `#define <macro_name> 1` in `SDL_build_config.h`.
    pub macro_name: &'static str,
    /// Human-readable description of what the window lacks without this piece.
    pub lacks: &'static str,
    /// Development packages providing the missing headers.
    pub packages: &'static str,
}

/// SDL3 video features checked in `SDL_build_config.h` on Linux.
pub const PIECES: &[Piece] = &[
    Piece {
        macro_name: "SDL_VIDEO_VULKAN",
        lacks: "Vulkan presentation surfaces",
        packages: "libvulkan-dev (Debian/Ubuntu), vulkan-headers (Arch)",
    },
    Piece {
        macro_name: "SDL_VIDEO_DRIVER_WAYLAND",
        lacks: "Wayland windowing",
        packages: "libwayland-dev libxkbcommon-dev (Debian/Ubuntu), wayland libxkbcommon (Arch)",
    },
    Piece {
        macro_name: "SDL_VIDEO_DRIVER_X11",
        lacks: "X11 windowing",
        packages: "libx11-dev libxext-dev (Debian/Ubuntu), libx11 libxext (Arch)",
    },
    Piece {
        macro_name: "SDL_VIDEO_DRIVER_X11_XINPUT2",
        lacks: "X11 XInput2 relative pointer input",
        packages: "libxi-dev (Debian/Ubuntu), libxi (Arch)",
    },
    Piece {
        macro_name: "SDL_VIDEO_DRIVER_X11_XRANDR",
        lacks: "X11 RandR display enumeration",
        packages: "libxrandr-dev (Debian/Ubuntu), libxrandr (Arch)",
    },
];

/// Reads `CMAKE_BUILD_TYPE` from SDL3's `CMakeCache.txt`.
pub fn build_type(cache: &str) -> Option<String> {
    for line in cache.lines() {
        let trimmed = line.trim();
        if trimmed.is_empty() || trimmed.starts_with('#') || trimmed.starts_with("//") {
            continue;
        }
        let Some((key, value)) = trimmed.split_once('=') else {
            continue;
        };
        let name = key.split_once(':').map_or(key, |(n, _)| n);
        if name == "CMAKE_BUILD_TYPE" {
            let value = value.trim();
            if !value.is_empty() {
                return Some(value.to_owned());
            }
        }
    }
    None
}

/// Returns the path to SDL3's generated `SDL_build_config.h` for `build_type`.
pub fn config_path(sdl_out: &Path, build_type: &str) -> PathBuf {
    sdl_out
        .join("build")
        .join(format!("include-config-{}", build_type.to_ascii_lowercase()))
        .join("build_config")
        .join("SDL_build_config.h")
}

/// Returns all required [`PIECES`] not enabled as `#define <NAME> 1` in `config`.
pub fn missing(config: &str) -> Vec<&'static Piece> {
    PIECES
        .iter()
        .filter(|piece| !is_enabled(config, piece.macro_name))
        .collect()
}

/// Checks whether `config` contains `#define <macro_name> 1`.
fn is_enabled(config: &str, macro_name: &str) -> bool {
    config.lines().any(|line| {
        let mut parts = line.split_whitespace();
        parts.next() == Some("#define")
            && parts.next() == Some(macro_name)
            && parts.next() == Some("1")
    })
}

/// Formats a `cargo clean` command to rebuild `sdl3-sys` after installing headers.
pub fn clean_command(out_dir: &Path, target: &str) -> String {
    let mut cmd = String::from("cargo clean -p sdl3-sys");
    let has_component = |name: &str| out_dir.components().any(|c| c.as_os_str() == name);
    if !target.is_empty() && has_component(target) {
        cmd.push_str(" --target ");
        cmd.push_str(target);
    }
    if has_component("release") {
        cmd.push_str(" --release");
    }
    cmd
}

/// Reports whether `RUSTC_WRAPPER` appears to be `kache`.
pub fn under_kache(wrapper: Option<&OsStr>) -> bool {
    wrapper
        .and_then(|value| Path::new(value).file_stem())
        .and_then(OsStr::to_str)
        .is_some_and(|stem| stem.eq_ignore_ascii_case("kache"))
}

/// Formats the build failure describing missing SDL3 features and recovery steps.
pub fn message(missing: &[&'static Piece], clean: &str, kache: bool) -> String {
    let mut out = String::from("SDL3 was built without required Linux video support:\n");
    for piece in missing {
        out.push_str(&format!(
            "  - {} (without it: {}; install: {})\n",
            piece.macro_name, piece.lacks, piece.packages
        ));
    }
    out.push_str("Install the missing development packages and rebuild sdl3-sys with:\n  ");
    out.push_str(clean);
    if kache {
        out.push_str("\nNote: kache is active; clear cached sdl3-sys artifacts if the error persists.");
    }
    out
}

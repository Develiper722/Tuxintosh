// SPDX-License-Identifier: GPL-3.0-or-later
//! Tuxintosh: pair an unambiguous AMD GPU with its Vulkan name and dedicated VRAM.
//!
//! Rust port of `_amd_video_device` / `video_device` from
//! `scripts/pc-inventory.py`, with the same semantics:
//! - `TUXINTOSH_RENDER_NODE` must be `/dev/dri/renderD<N>` when set.
//! - Exactly one matching AMD render node, else no answer (mixed iGPU+dGPU
//!   systems must pin the node explicitly).
//! - VRAM is validated (0 < MiB <= 4 TiB) *before* probing Vulkan.
//! - The Vulkan device must be discrete, vendor 0x1002, deviceID equal to
//!   the sysfs PCI id, exactly one match, printable ASCII name.
//!
//! CLI: prints `<name>, <mib>` and exits 0 on a match, exits 1 otherwise.
//! Flags: `--drm DIR` (default /sys/class/drm), `--vulkaninfo PATH`,
//! `--nvidia-smi PATH` (used for the non-AMD fallback, as in Python).

use std::collections::HashMap;
use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::{Duration, Instant};

const AMD_VENDOR: u32 = 0x1002;
const MAX_MIB: i64 = 1 << 22;

fn parse_hex(s: &str) -> Option<u32> {
    let t = s.trim();
    let t = t.strip_prefix("0x").or_else(|| t.strip_prefix("0X")).unwrap_or(t);
    if t.is_empty() || !t.chars().all(|c| c.is_ascii_hexdigit()) {
        return None;
    }
    u32::from_str_radix(t, 16).ok()
}

fn run_timeout(cmd: &mut Command, timeout: Duration) -> Option<String> {
    cmd.stdout(Stdio::piped()).stderr(Stdio::null());
    let mut child = cmd.spawn().ok()?;
    let start = Instant::now();
    loop {
        match child.try_wait() {
            Ok(Some(_status)) => {
                let out = child.wait_with_output().ok()?;
                if !out.status.success() {
                    return None;
                }
                return String::from_utf8(out.stdout).ok();
            }
            Ok(None) => {
                if start.elapsed() > timeout {
                    let _ = child.kill();
                    let _ = child.wait();
                    return None;
                }
                std::thread::sleep(Duration::from_millis(25));
            }
            Err(_) => return None,
        }
    }
}

fn is_render_name(name: &str) -> bool {
    match name.strip_prefix("renderD") {
        Some(rest) => !rest.is_empty() && rest.bytes().all(|b| b.is_ascii_digit()),
        None => false,
    }
}

/// Port of pc-inventory.py `_amd_video_device`.
fn amd_video_device(
    env: &dyn Fn(&str) -> Option<String>,
    drm: &Path,
    vulkaninfo: &Path,
) -> Option<(String, u64)> {
    // Node pinning: parent must be /dev/dri, name renderD<N>.
    let node_name: Option<String> = match env("TUXINTOSH_RENDER_NODE") {
        Some(node) => {
            let p = Path::new(&node);
            let resolved = fs::canonicalize(p).unwrap_or_else(|_| p.to_path_buf());
            let parent_ok = resolved.parent().map(|p| p == Path::new("/dev/dri")).unwrap_or(false);
            let name = resolved.file_name()?.to_str()?;
            if !parent_ok || !is_render_name(name) {
                return None;
            }
            Some(name.to_string())
        }
        None => None,
    };

    // Collect AMD render nodes under drm.
    let mut devices: Vec<PathBuf> = Vec::new();
    for entry in fs::read_dir(drm).ok()? {
        let entry = entry.ok()?;
        let name = entry.file_name().to_string_lossy().into_owned();
        if !is_render_name(&name) {
            continue;
        }
        if let Some(want) = &node_name {
            if want != &name {
                continue;
            }
        }
        let device = entry.path().join("device");
        let vendor_txt = fs::read_to_string(device.join("vendor")).ok()?;
        if parse_hex(&vendor_txt)? == AMD_VENDOR {
            devices.push(device);
        }
    }
    if devices.len() != 1 {
        return None;
    }
    let device = &devices[0];
    let pci_id = parse_hex(&fs::read_to_string(device.join("device")).ok()?)?;
    let vram_bytes: i64 = fs::read_to_string(device.join("mem_info_vram_total"))
        .ok()?
        .trim()
        .parse()
        .ok()?;
    let mib = vram_bytes >> 20;
    if mib <= 0 || mib > MAX_MIB {
        return None;
    }

    // Probe Vulkan with the same environment treatment as Python.
    let mut cmd = Command::new(vulkaninfo);
    cmd.arg("--summary");
    cmd.env_clear();
    for (k, v) in env::vars() {
        cmd.env(k, v);
    }
    cmd.env("LC_ALL", "C");
    if let Some(icd) = env("TUX_GPU_ICD") {
        cmd.env("VK_DRIVER_FILES", &icd);
        cmd.env("VK_ICD_FILENAMES", &icd);
    }
    let summary = run_timeout(&mut cmd, Duration::from_secs(2))?;

    // Parse GPU blocks; malformed numeric fields poison the whole probe,
    // mirroring Python (ValueError caught by the caller -> None).
    let mut matches: Vec<String> = Vec::new();
    let mut fields: HashMap<String, String> = HashMap::new();
    let mut in_block = false;
    let flush = |fields: &HashMap<String, String>, matches: &mut Vec<String>| -> Option<()> {
        if fields.get("deviceType").map(|s| s.as_str()) == Some("PHYSICAL_DEVICE_TYPE_DISCRETE_GPU") {
            let vid = parse_hex(fields.get("vendorID").map(|s| s.as_str()).unwrap_or("0"))?;
            let did = parse_hex(fields.get("deviceID").map(|s| s.as_str()).unwrap_or("0"))?;
            if vid == AMD_VENDOR && did == pci_id {
                matches.push(fields.get("deviceName").cloned().unwrap_or_default());
            }
        }
        Some(())
    };
    for line in summary.lines() {
        let t = line.trim_start_matches([' ', '\t']);
        if is_gpu_header(t) {
            if in_block {
                flush(&fields, &mut matches)?;
            }
            fields.clear();
            in_block = true;
            continue;
        }
        if !in_block {
            continue;
        }
        if let Some(eq) = t.find('=') {
            let key = t[..eq].trim_end_matches([' ', '\t']);
            if !key.is_empty() && key.chars().all(|c| c.is_ascii_alphanumeric() || c == '_') {
                let val = t[eq + 1..].trim_start_matches([' ', '\t']);
                fields.insert(key.to_string(), val.to_string());
            }
        }
    }
    if in_block {
        flush(&fields, &mut matches)?;
    }
    if matches.len() == 1 {
        let name = &matches[0];
        if !name.is_empty() && name.len() <= 255 && name.bytes().all(|b| (0x20..=0x7e).contains(&b)) {
            return Some((name.clone(), mib as u64));
        }
    }
    None
}

fn is_gpu_header(t: &str) -> bool {
    match t.strip_prefix("GPU") {
        Some(rest) => match rest.find(':') {
            Some(i) => !rest[..i].is_empty() && rest[..i].bytes().all(|b| b.is_ascii_digit()),
            None => false,
        },
        None => false,
    }
}


/// Port of pc-inventory.py `video_device` (AMD + NVIDIA fallback).
fn video_device(
    env: &dyn Fn(&str) -> Option<String>,
    drm: &Path,
    vulkaninfo: &Path,
    nvidia_smi: &Path,
) -> Option<(String, u64)> {
    if env("TUX_GPU_VENDOR").as_deref() == Some("amd") {
        return amd_video_device(env, drm, vulkaninfo);
    }
    let mut cmd = Command::new(nvidia_smi);
    cmd.args(["--query-gpu=name,memory.total", "--format=csv,noheader,nounits"]);
    let out = run_timeout(&mut cmd, Duration::from_secs(2))?;
    let rows: Vec<&str> = out.lines().collect();
    if rows.len() == 1 {
        if let Some((model, size)) = rows[0].rsplit_once(", ") {
            let size: i64 = size.trim().parse().ok()?;
            if !model.is_empty()
                && model.len() <= 255
                && model.bytes().all(|b| (0x20..=0x7e).contains(&b))
                && size > 0
                && size <= MAX_MIB
            {
                return Some((model.to_string(), size as u64));
            }
        }
    }
    None
}

fn main() {
    let args: Vec<String> = env::args().skip(1).collect();
    let mut drm = PathBuf::from("/sys/class/drm");
    let mut vulkaninfo = PathBuf::from("/usr/bin/vulkaninfo");
    let mut nvidia_smi = PathBuf::from("/usr/bin/nvidia-smi");
    let mut it = args.iter();
    while let Some(a) = it.next() {
        match a.as_str() {
            "--drm" => if let Some(v) = it.next() { drm = PathBuf::from(v); },
            "--vulkaninfo" => if let Some(v) = it.next() { vulkaninfo = PathBuf::from(v); },
            "--nvidia-smi" => if let Some(v) = it.next() { nvidia_smi = PathBuf::from(v); },
            "-h" | "--help" => {
                eprintln!("usage: amd-inventory [--drm DIR] [--vulkaninfo PATH] [--nvidia-smi PATH]");
                eprintln!("prints '<name>, <mib>' for an unambiguous GPU, else exits 1");
                return;
            }
            other => {
                eprintln!("amd-inventory: unknown argument {other}");
                std::process::exit(2);
            }
        }
    }
    let get = |k: &str| env::var(k).ok();
    match video_device(&get, &drm, &vulkaninfo, &nvidia_smi) {
        Some((name, mib)) => println!("{name}, {mib}"),
        None => std::process::exit(1),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::PermissionsExt;
    use std::time::{SystemTime, UNIX_EPOCH};

    const NAME_9060: &str = "AMD Radeon RX 9060 XT (RADV GFX1200)";
    const NAME_7600XT: &str = "AMD Radeon RX 7600 XT (RADV NAVI33)";

    fn summary(devices: &[(u32, u32, &str, &str)]) -> String {
        // (vendorID, deviceID, deviceType, deviceName)
        let mut s = String::from("Devices:\n========\n");
        for (i, (vid, did, dtype, name)) in devices.iter().enumerate() {
            s += &format!(
                "GPU{i}:\n    vendorID           = {vid:#x}\n    deviceID           = {did:#x}\n    deviceType         = {dtype}\n    deviceName         = {name}\n"
            );
        }
        s
    }

    fn tempdir(tag: &str) -> PathBuf {
        let n = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let p = env::temp_dir().join(format!("amd-inv-test-{tag}-{}-{n}", std::process::id()));
        fs::create_dir_all(&p).unwrap();
        p
    }

    fn add_card(drm: &Path, render: &str, vendor: &str, device: &str, vram: &str) {
        let dev = drm.join(render).join("device");
        fs::create_dir_all(&dev).unwrap();
        fs::write(dev.join("vendor"), vendor).unwrap();
        fs::write(dev.join("device"), device).unwrap();
        fs::write(dev.join("mem_info_vram_total"), vram).unwrap();
    }

    fn fake_vulkaninfo(dir: &Path, out: &str) -> PathBuf {
        let p = dirManager(dir);
        fs::write(&p, format!("#!/bin/sh\ncat <<'EOF'\n{out}EOF\n")).unwrap();
        fs::set_permissions(&p, fs::Permissions::from_mode(0o755)).unwrap();
        p
    }
    fn dirManager(dir: &Path) -> PathBuf { dir.join("fake-vulkaninfo") }

    fn env_of(pairs: &[(&str, &str)]) -> impl Fn(&str) -> Option<String> {
        let m: HashMap<String, String> = pairs.iter().map(|(k, v)| (k.to_string(), v.to_string())).collect();
        move |k: &str| m.get(k).cloned()
    }

    #[test]
    fn exact_vulkan_name_and_dedicated_mib_9060xt() {
        let t = tempdir("9060");
        let drm = t.join("drm");
        add_card(&drm, "renderD128", "0x1002", "0x7590", &(16304i64 << 20).to_string());
        add_card(&drm, "renderD129", "0x10de", "0x2c02", "8192");
        let vi = fake_vulkaninfo(&t, &summary(&[(0x1002, 0x7590, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", NAME_9060)]));
        let env = env_of(&[("TUX_GPU_VENDOR", "amd")]);
        assert_eq!(amd_video_device(&env, &drm, &vi), Some((NAME_9060.into(), 16304)));
        let _ = fs::remove_dir_all(&t);
    }

    #[test]
    fn navi33_7600xt_with_real_sysfs_values() {
        // RX 7600 XT on the dev box: renderD128 0x7480, 17163091968 B VRAM.
        let t = tempdir("navi33");
        let drm = t.join("drm");
        add_card(&drm, "renderD128", "0x1002", "0x7480", "17163091968");
        add_card(&drm, "renderD129", "0x1002", "0x164e", "536870912"); // Raphael iGPU
        let vi = fake_vulkaninfo(&t, &summary(&[
            (0x1002, 0x7480, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", NAME_7600XT),
            (0x1002, 0x164e, "PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU", "AMD Radeon Graphics (RADV RAPHAEL_MENDOCINO)"),
        ]));
        // Two AMD nodes, no pin -> ambiguous (mirrors Python).
        let env = env_of(&[("TUX_GPU_VENDOR", "amd")]);
        assert_eq!(amd_video_device(&env, &drm, &vi), None);
        // Pinned to the dGPU -> exact name + 16368 MiB.
        let env = env_of(&[("TUX_GPU_VENDOR", "amd"), ("TUXINTOSH_RENDER_NODE", "/dev/dri/renderD128")]);
        assert_eq!(amd_video_device(&env, &drm, &vi), Some((NAME_7600XT.into(), 16368)));
        let _ = fs::remove_dir_all(&t);
    }

    #[test]
    fn multiple_cards_require_unambiguous_pair() {
        let t = tempdir("multi");
        let drm = t.join("drm");
        add_card(&drm, "renderD128", "0x1002", "0x7590", &(16304i64 << 20).to_string());
        add_card(&drm, "renderD129", "0x1002", "0x7590", &(16304i64 << 20).to_string());
        let vi = fake_vulkaninfo(&t, &summary(&[(0x1002, 0x7590, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", NAME_9060)]));
        let env = env_of(&[("TUX_GPU_VENDOR", "amd")]);
        assert_eq!(amd_video_device(&env, &drm, &vi), None);
        for node in ["/dev/dri/renderD130", "/dev/dri/card0", "/tmp/renderD128"] {
            let env = env_of(&[("TUX_GPU_VENDOR", "amd"), ("TUXINTOSH_RENDER_NODE", node)]);
            assert_eq!(amd_video_device(&env, &drm, &vi), None, "node={node}");
        }
        let env = env_of(&[("TUX_GPU_VENDOR", "amd"), ("TUXINTOSH_RENDER_NODE", "/dev/dri/renderD128")]);
        assert_eq!(amd_video_device(&env, &drm, &vi), Some((NAME_9060.into(), 16304)));
        let dup = summary(&[
            (0x1002, 0x7590, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", NAME_9060),
            (0x1002, 0x7590, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", NAME_9060),
        ]);
        let vi2 = fake_vulkaninfo(&t, &dup);
        assert_eq!(amd_video_device(&env, &drm, &vi2), None);
        let _ = fs::remove_dir_all(&t);
    }

    #[test]
    fn uses_capacity_of_selected_gpu() {
        let t = tempdir("capacity");
        let drm = t.join("drm");
        add_card(&drm, "renderD128", "0x1002", "0x7590", &(16304i64 << 20).to_string());
        add_card(&drm, "renderD129", "0x1002", "0x73ff", &(8192i64 << 20).to_string());
        let name = "AMD Radeon RX 6600 (RADV NAVI23)";
        let vi = fake_vulkaninfo(&t, &summary(&[
            (0x1002, 0x7590, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", NAME_9060),
            (0x1002, 0x73ff, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", name),
        ]));
        let env = env_of(&[("TUX_GPU_VENDOR", "amd"), ("TUXINTOSH_RENDER_NODE", "/dev/dri/renderD129")]);
        assert_eq!(amd_video_device(&env, &drm, &vi), Some((name.into(), 8192)));
        let _ = fs::remove_dir_all(&t);
    }

    #[test]
    fn skip_integrated_mismatched_and_invalid_devices() {
        let t = tempdir("skip");
        let drm = t.join("drm");
        add_card(&drm, "renderD128", "0x1002", "0x7590", &(16304i64 << 20).to_string());
        let env = env_of(&[("TUX_GPU_VENDOR", "amd")]);
        for (vid, did, dtype, name) in [
            (0x1002, 0x7590, "PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU", NAME_9060),
            (0x10de, 0x7590, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", NAME_9060),
            (0x1002, 0x1234, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", NAME_9060),
            (0x1002, 0x7590, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", &"A".repeat(256)[..]),
            (0x1002, 0x7590, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", "Bad\tName"),
        ] {
            let vi = fake_vulkaninfo(&t, &summary(&[(vid, did, dtype, name)]));
            assert_eq!(amd_video_device(&env, &drm, &vi), None, "{dtype} {name:.20}");
        }
        let _ = fs::remove_dir_all(&t);
    }

    #[test]
    fn unavailable_inventory_leaves_kernel_default() {
        let t = tempdir("unavail");
        let drm = t.join("drm");
        add_card(&drm, "renderD128", "0x1002", "0x7590", &(16304i64 << 20).to_string());
        let env = env_of(&[("TUX_GPU_VENDOR", "amd")]);
        // vulkaninfo missing
        assert_eq!(amd_video_device(&env, &drm, &t.join("no-such-vulkaninfo")), None);
        // Invalid VRAM: probe must not run (marker file proves it).
        let marker = t.join("probe-ran");
        let vi = t.join("fake-vulkaninfo");
        fs::write(&vi, format!("#!/bin/sh\ntouch {}\ncat <<'EOF'\n{}EOF\n", marker.display(),
            summary(&[(0x1002, 0x7590, "PHYSICAL_DEVICE_TYPE_DISCRETE_GPU", NAME_9060)]))).unwrap();
        fs::set_permissions(&vi, fs::Permissions::from_mode(0o755)).unwrap();
        for size in ["0", "-1", "invalid", &format!("{}", ((1u64 << 22) + 1) << 20)] {
            fs::write(drm.join("renderD128/device/mem_info_vram_total"), size).unwrap();
            assert_eq!(amd_video_device(&env, &drm, &vi), None, "size={size}");
        }
        assert!(!marker.exists());
        let _ = fs::remove_dir_all(&t);
    }

    #[test]
    fn nvidia_unchanged() {
        let t = tempdir("nvidia");
        let smi = t.join("fake-nvidia-smi");
        fs::write(&smi, "#!/bin/sh\necho 'NVIDIA GeForce RTX 2070, 8192'\n").unwrap();
        fs::set_permissions(&smi, fs::Permissions::from_mode(0o755)).unwrap();
        let drm = t.join("drm");
        fs::create_dir_all(&drm).unwrap();
        for pairs in [&[][..], &[("TUX_GPU_VENDOR", "nvidia")][..]] {
            let env = env_of(pairs);
            assert_eq!(
                video_device(&env, &drm, &t.join("unused-vi"), &smi),
                Some(("NVIDIA GeForce RTX 2070".into(), 8192))
            );
        }
        let _ = fs::remove_dir_all(&t);
    }
}

# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the launcher and Linux app bridge without a GPU or desktop."""
import os
from pathlib import Path
import runpy
import unittest
from unittest.mock import patch


repo = Path(__file__).resolve().parents[2]
graphics_environment = runpy.run_path(str(repo / "scripts/tuxintosh-launch"))["graphics_environment"]
manager = runpy.run_path(str(repo / "desktop/linux-apps"))["Manager"]


class PortalGraphics(unittest.TestCase):
    def portal(self, source):
        with patch.dict(os.environ, source, clear=True):
            result = manager._base_env(None)
            self.assertEqual(dict(os.environ), source)
            return result

    def test_radv(self):
        inherited = dict(__GLX_VENDOR_LIBRARY_NAME="nvidia", __NV_PRIME_RENDER_OFFLOAD="1",
                         __EGL_VENDOR_LIBRARY_FILENAMES="/old/nvidia.json",
                         VK_ICD_FILENAMES="/old/nvidia.json", VK_DRIVER_FILES="/old/nvidia.json",
                         VK_INSTANCE_LAYERS="VK_LAYER_TUXINTOSH_portal", DRI_PRIME="1")
        selected = dict(TUX_GPU_VENDOR="amd", TUX_GPU_ICD="/drivers/radeon_icd.x86_64.json",
                        DRI_PRIME="pci-0000_0a_00_0", TUXINTOSH_RENDER_NODE="/dev/dri/renderD129")
        result = self.portal(graphics_environment(inherited, selected))
        self.assertEqual(result, dict(selected, VK_DRIVER_FILES=selected["TUX_GPU_ICD"],
                                      VK_ICD_FILENAMES=selected["TUX_GPU_ICD"]))

    def test_nvidia(self):
        for src, icd in [({}, "/usr/share/vulkan/icd.d/nvidia_icd.json"),
                         (dict(TUX_GPU_VENDOR="nvidia", TUX_GPU_ICD="/drivers/nv.json"), "/drivers/nv.json")]:
            with self.subTest(src=src):
                result = self.portal(src)
                self.assertEqual(result["VK_DRIVER_FILES"], icd)
                self.assertEqual(result["VK_ICD_FILENAMES"], icd)
                self.assertIn("nvidia", result["__EGL_VENDOR_LIBRARY_FILENAMES"])
                self.assertEqual(result["__GL_SHADER_DISK_CACHE"], "0")


if __name__ == "__main__":
    unittest.main()

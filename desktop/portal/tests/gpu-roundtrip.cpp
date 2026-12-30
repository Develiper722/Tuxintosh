// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise direct and staged imports with a synthetic image. This uses two
// Vulkan device instances, no compositor, guest, window or display capture.
#define main unused_broker_entrypoint
#include "../broker/broker.cpp"
#undef main
#include "../layer/completion.hpp"
#include "../layer/direct.hpp"
#include <iostream>
static void testMod(GPU &source, Broker &bridge, uint64_t mod, unsigned seq) {
    constexpr unsigned w = 128, h = 64, bytes = w * h * 4;
    auto upload = source.buffer(bytes, true);
    auto readback = source.buffer(bytes, true);
    std::vector<uint8_t> pixels(bytes);
    for (unsigned i = 0; i < bytes; i++)
        pixels[i] = uint8_t((i ^ (i / (4 * w)) ^ seq) * 43);
    void *mapped = nullptr;
    VK(vkMapMemory(source.dev, upload->mem, 0, bytes, 0, &mapped));
    memcpy(mapped, pixels.data(), bytes);
    vkUnmapMemory(source.dev, upload->mem);
    // Export a filled image in the same explicit layout a Wayland client provides.
    VkImageDrmFormatModifierListCreateInfoEXT l{
        VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT};
    l.drmFormatModifierCount = 1;
    l.pDrmFormatModifiers = &mod;
    VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &l};
    ext.handleTypes = DMA;
    auto img = source.image(w, h, BGRA, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                            DRM, &ext);
    source.allocate(img, ~0u, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DMA);
    VkImageSubresource sub{VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT, 0, 0};
    VkSubresourceLayout layout{};
    vkGetImageSubresourceLayout(source.dev, img->img, &sub, &layout);
    source.begin();
    source.imagebar(img->img, VK_IMAGE_LAYOUT_UNDEFINED, DST, 0, WR);
    VkBufferImageCopy region{};
    region.imageSubresource = BASE;
    region.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(source.cmd, upload->buf, img->img, DST, 1, &region);
    source.imagebar(img->img, DST, GENERAL, WR, 0, source.family, FOREIGN);
    source.finish();
    // Direct transfers import the image into the receiver's command buffer.
    {
        auto output =
            bridge.image(w, h, BGRA, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_IMAGE_TILING_OPTIMAL, nullptr);
        bridge.allocate(output, ~0u, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        auto directPixels = bridge.buffer(bytes, true);
        auto directFd = source.exportfd(img, DMA);
        int channel = -1;
        Response r{{'R', 'A', 'W', '2'}, 1, 1,  seq, w, h, uint32_t(layout.offset), uint32_t(layout.rowPitch),
                   DRM_FORMAT_ARGB8888,  0, mod};
        bridge.begin();
        bridge.imagebar(output->img, VK_IMAGE_LAYOUT_UNDEFINED, DST, 0, WR);
        check(directCopy(bridge.dev, vkGetDeviceProcAddr, bridge.cmd, output->img, DST, bridge.family, r,
                         directFd.fd, channel),
              "direct import failed");
        bridge.imagebar(output->img, DST, SRC, WR, RD);
        vkCmdCopyImageToBuffer(bridge.cmd, output->img, SRC, directPixels->buf, 1, &region);
        bridge.finish();
        portal_submitted(bridge.dev, bridge.queue, bridge.cmd, true);
        portal_cleanup(bridge.dev);
        VK(vkMapMemory(bridge.dev, directPixels->mem, 0, bytes, 0, &mapped));
        bool correct = !memcmp(mapped, pixels.data(), bytes);
        vkUnmapMemory(bridge.dev, directPixels->mem);
        check(correct, "direct pixel mismatch");
    }
    // The broker imports the DMA-BUF and stages it in an exportable buffer.
    Frame msg{{'D', 'M', 'A', '2'},
              1,
              seq,
              w,
              h,
              DRM_FORMAT_ARGB8888,
              uint32_t(layout.rowPitch),
              uint32_t(layout.offset),
              0,
              1,
              mod,
              1,
              0};
    bridge.validate(msg);
    bridge.push(msg, source.exportfd(img, DMA));
    auto &snap = bridge.ready.front();
    auto fd = bridge.exportfd(snap.buffer, OPAQUE);
    auto size = (uint64_t(snap.info.hi) << 32) | snap.info.lo;
    auto out = source.buffer(bytes, false, &fd, snap.info.type, size);
    source.begin();
    source.bufbar(out->buf, 0, RD, EXTERNAL, source.family);
    VkBufferCopy copy{0, 0, bytes};
    vkCmdCopyBuffer(source.cmd, out->buf, readback->buf, 1, &copy);
    source.finish();
    VK(vkMapMemory(source.dev, readback->mem, 0, bytes, 0, &mapped));
    bool match = !memcmp(mapped, pixels.data(), bytes);
    vkUnmapMemory(source.dev, readback->mem);
    check(match, "pixel mismatch");
    std::cerr << "PASS direct and staged, modifier 0x" << std::hex << mod << std::dec << " " << bytes
              << " bytes\n";
}
int main() {
    try {
        GPU source;
        Broker bridge("unused", false);
        auto producer = apf::portalDevice(source.physical);
        auto consumer = apf::portalDevice(bridge.physical);
        check(producer && consumer && producer->render == consumer->render, "render node mismatch");
        unsigned tests = 0;
        for (auto m : source.modifiers(BGRA)) {
            if (m.drmFormatModifierPlaneCount != 1 ||
                !(m.drmFormatModifierTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
                continue;
            if (!(source.features(BGRA, m.drmFormatModifier,
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) &
                  VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT))
                continue;
            testMod(source, bridge, m.drmFormatModifier, ++tests);
        }
        check(tests > 0, "no testable single plane modifiers");
    } catch (const std::exception &e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
}

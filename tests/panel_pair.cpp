// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual sender and protocol reader on a private socket pair.
#include <cassert>

#if defined(__GNUC__) && !defined(__clang__)
using __fp16 = _Float16;  // Host GCC spelling of the half-float panel format.
#endif
#include "../kernel/hostlink.cpp"
namespace idroid {
uint32_t g_log_mask;
void logf(const char*, ...) {}
int create_host_thread(pthread_t* t, const pthread_attr_t* a, void* (*fn)(void*), void* arg) {
  return pthread_create(t, a, fn, arg);
}
}
using namespace idroid::hostlink;
static std::atomic<unsigned> reads[2]{};
static std::atomic<bool> half_float{false};
static uint16_t rgba[4] = {0x3c00, 0, 0x3c00, 0x3c00};
static uint32_t pixels[2][6] = {{11,12,13,14,15,16}, {21,22,23,24,25,26}};
static bool get_frame(Picture* p, unsigned head) {
  ++reads[head];
  if (head && half_float.load()) *p = {reinterpret_cast<uint8_t*>(rgba), 1, 1, 8, true};
  else *p = {reinterpret_cast<uint8_t*>(pixels[head]), 3, 2, 12, false};
  return true;
}
static void release_frame() {}
int main(int argc, char**) {
  alarm(5);
  g_started = true; // Never create a TCP listener.
  g_refresh_hz = 72;
  g_dual_panel = argc > 1;
  for (unsigned i = 0; i < 2; ++i) set_scanout(get_frame, release_frame, i);
  int sockets[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
  pthread_t t;
  assert(!pthread_create(&t, nullptr, serve_client, reinterpret_cast<void*>(intptr_t(sockets[0]))));
  int fd = sockets[1];
  uint32_t words[8];
  auto header = [&] { assert(read_all(fd, words, 16)); return words[0]; };
  assert(header() == kPanelPower && words[2] == 72 && words[3] == kPanelBgrx);
  assert(header() == kPanelFrame && words[1] == 3 && words[2] == 2);
  assert(read_all(fd, words, 24));
  assert(!reads[1]);
  auto request = [&](unsigned cap) {
    uint32_t msg[5] = {kPanelBgrx, 1, cap, 0, 0};
    assert(write_all(fd, msg, sizeof msg));
  };
  auto rectangle = [&](unsigned head, unsigned x, unsigned y, unsigned w, unsigned h, uint32_t first) {
    assert(header() == (head ? kPanelBgrx2 : kPanelBgrx) && words[1] == 3 && words[2] == 2);
    assert(read_all(fd, words, 16));
    assert(words[0] == x && words[1] == y && words[2] == w && words[3] == h);
    assert(read_all(fd, words, w * h * 4) && words[0] == first);
  };
  request(0);
  rectangle(0, 0,0,3,2,11);
  assert(!reads[1]);
  request(kPanelBgrx2);
  if (g_dual_panel) {
    rectangle(1, 0,0,3,2,21);
    const auto left_reads = reads[0].load();
    pixels[1][4] = 202;
    changed(false, 1);
    rectangle(1, 1,1,1,1,202);
    assert(reads[0] == left_reads);
    half_float = true;
    changed(false, 1);
    assert(header() == kPanelFrame2 && words[1] == 1 && words[2] == 1);
    assert(read_all(fd, words, 4) && words[0] == 0xffff00ff);
    half_float = false;
    changed(false, 1);
    rectangle(1, 0,0,3,2,21);
    assert(reads[0] == left_reads);
  }
  pixels[0][2] = 301;
  changed(false, 0);
  rectangle(0, 2,0,1,1,301);
  if (!g_dual_panel) assert(!reads[1]);
  shutdown(fd, SHUT_RDWR);
  close(fd);
  assert(!pthread_join(t, nullptr));
  puts(g_dual_panel ? "OK shared 72 Hz, legacy and dual clients, per-screen BGRX damage and RGBA fallback"
                    : "OK opt-out keeps legacy wire format even when the client requests two panels");
}

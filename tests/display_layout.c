// SPDX-License-Identifier: GPL-3.0-or-later
// Simulated CoreGraphics, never loads a framework or accesses a display.
#include <assert.h>
#include <stdio.h>
#define TEST_LAYOUT
#include "../guest/session/display_layout.h"

enum { L = 123, R = 7 };
static unsigned heads = 2, serial_r = kRightSerial, primary = L, mirror;
static int busy, fail_at, begins, complete, cancels, moves, unmirror;
static DisplayBounds left = {0, 0, 1920, 1080}, right = {1920, 0, 1920, 1080};

static int online(unsigned max, DisplayID* out, unsigned* n) {
  assert(max >= 3);
  out[0] = R; out[1] = L; out[2] = 84;
  *n = heads;
  return 0;
}
static unsigned main_id(void) { return primary; }
static unsigned serial(unsigned display) { return display == L ? kLeftSerial : serial_r; }
static unsigned active(unsigned display) { return !busy && display != mirror; }
static unsigned source(unsigned display) { return display == mirror ? (display == L ? R : L) : 0; }
static DisplayBounds bounds(unsigned display) { return display == L ? left : right; }
static int begin(void** config) {
  ++begins;
  *config = &moves;
  return fail_at == 1;
}
static int unclone(void* config, unsigned id, unsigned master) {
  assert(config == &moves && id == mirror && !master);
  ++unmirror;
  return fail_at == 2;
}
static int position(void* config, unsigned id, int x, int y) {
  assert(config == &moves && y == 0 && (id == L || id == R));
  assert(x == (id == L ? 0 : (int)left.width));
  ++moves;
  return fail_at == (id == L ? 3 : 4);
}
static int commit(void* config, unsigned option) {
  assert(config == &moves && option == 1);
  ++complete;
  return fail_at == 5;
}
static int cancel(void* config) {
  assert(config == &moves);
  ++cancels;
  return 0;
}

static struct DisplayAPI cg = {online, main_id, serial, active, source, bounds, begin, unclone, position, commit, cancel};
static enum LayoutResult step(int allow) {
  int err = 0;
  enum LayoutResult result = display_step(&cg, allow, &err);
  assert(!!err == (result == kConfigError));
  return result;
}
int main(void) {
  assert(step(1) == kCorrect); // CG enumeration deliberately returns right first.
  heads = 1; assert(step(1) == kWait);
  heads = 3; assert(step(1) == kWait);
  heads = 2; serial_r = kLeftSerial; assert(step(1) == kWait);
  serial_r = 0; assert(step(1) == kWait);
  serial_r = kRightSerial; busy = 1; assert(step(1) == kWait);
  busy = 0; left.width = 0; assert(step(1) == kWait);
  left.width = 1600; assert(step(0) == kWait);
  assert(begins == 0 && moves == 0);
  assert(step(1) == kCommitted && moves == 2 && complete == 1);
  right.x = 1600; assert(step(1) == kCorrect);
  primary = R; assert(step(1) == kCommitted && moves == 4);
  primary = L; right.y = 40; assert(step(1) == kCommitted && moves == 6);
  mirror = L; assert(step(1) == kCommitted && unmirror == 1 && moves == 6);
  mirror = R; assert(step(1) == kCommitted && unmirror == 2 && moves == 6);
  fail_at = 2; assert(step(1) == kConfigError && cancels == 1);
  mirror = 0; fail_at = 1; assert(step(1) == kConfigError && cancels == 1);
  fail_at = 3; assert(step(1) == kConfigError && cancels == 2);
  fail_at = 4; assert(step(1) == kConfigError && cancels == 3);
  fail_at = 5; assert(step(1) == kConfigError && cancels == 3 && complete == 6);
  puts("PASS display identity, enumeration order, inactive and extra heads, logical width, main screen, mirroring, errors and no-op");
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Run in an Intel macOS guest on a volume supporting microsecond timestamps.
//   cc -std=c11 -D_DARWIN_C_SOURCE -Wall -Wextra -Werror tests/intel_utimes.c -o intel_utimes
//   ./intel_utimes
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

_Static_assert(sizeof(struct timeval) == 16 && offsetof(struct timeval, tv_usec) == 8 &&
               sizeof(suseconds_t) == 4, "expected Darwin LP64 timeval");

#define CHECK(expr) do { \
  errno = 0; \
  if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s (errno %d)\n", __LINE__, #expr, errno); \
    goto cleanup; \
  } \
} while (0)

// Archive extractors can leave the trailing bytes of each timeval uninitialized.
static void fill_padding(struct timeval *t, int value) {
  const size_t end = offsetof(struct timeval, tv_usec) + sizeof(t->tv_usec);
  memset((unsigned char *)t + end, value, sizeof(*t) - end);
}

static int matches(int fd, const struct timeval *t) {
  struct stat st;
  return fstat(fd, &st) == 0 &&
         st.st_atimespec.tv_sec == t[0].tv_sec && st.st_atimespec.tv_nsec == t[0].tv_usec * 1000L &&
         st.st_mtimespec.tv_sec == t[1].tv_sec && st.st_mtimespec.tv_nsec == t[1].tv_usec * 1000L;
}

int main(void) {
  char path[] = "/private/tmp/tuxintosh-utimes.XXXXXX";
  int fd = mkstemp(path);
  if (fd == -1) {
    perror("mkstemp");
    return 2;
  }
  int result = 1;
  struct timeval times[2] = {{1600000001, 0}, {1600000002, 999999}};
  fill_padding(&times[0], 0xa5);
  fill_padding(&times[1], 0x55);
  CHECK(utimes(path, times) == 0);
  CHECK(matches(fd, times));

  times[0].tv_usec = 234567;
  times[1].tv_usec = 123456;
  fill_padding(&times[0], 0x55);
  fill_padding(&times[1], 0xa5);
  CHECK(futimes(fd, times) == 0);
  CHECK(matches(fd, times));

  // Real out-of-range values must still fail without changing either time.
  struct timeval invalid[2] = {{1600000003, -1}, {1600000004, 0}};
  CHECK(utimes(path, invalid) == -1 && errno == EINVAL);
  invalid[0].tv_usec = 0;
  invalid[1].tv_usec = 1000000;
  CHECK(futimes(fd, invalid) == -1 && errno == EINVAL);
  CHECK(matches(fd, times));
  CHECK(utimes(path, NULL) == 0);
  CHECK(futimes(fd, NULL) == 0);
  result = 0;
cleanup:
  close(fd);
  if (unlink(path) != 0) {
    perror("unlink");
    return 2;
  }
  if (!result) puts("PASS Darwin utimes and futimes");
  return result;
}

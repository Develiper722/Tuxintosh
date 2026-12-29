// SPDX-License-Identifier: GPL-3.0-or-later
// Disposable Darwin-only regression. No actual code, signatures, or account data.
#include <sys/acl.h>
#include <sys/clonefile.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

// In a disposable Mac fixture run phases 0..3 in separate boots, keeping
// only /private/tmp/data and the private metadata directory between them.
// Require the fixture marker so it cannot run in a normal guest.
static int failures, checks;
#define CHECK(e)                                          \
  do {                                                    \
    errno = 0;                                            \
    ++checks;                                             \
    if (!(e)) {                                           \
      int err = errno;                                    \
      printf("FAIL %d %s errno=%d\n", __LINE__, #e, err); \
      ++failures;                                         \
    }                                                     \
  } while (0)
static const char *keys[] = {"org.tuxintosh.testdata", "com.apple.cs.CodeSignature"};
enum { Large = 9123, Small = 11 };
static unsigned char val[2][Large], buf[Large + 1];
struct testACL {
  uint32_t magic;
  uint8_t ids[32];
  uint32_t count, flags;
  uint8_t who[16];
  uint32_t kind, mask;
};
static struct testACL entry = {0x012cc16d, {0}, 1, 0, {0x42, 0x43, 0x44}, 2, 16};
static void mkdir_owner(void) {
  filesec_t s = filesec_init();
  uid_t uid = geteuid();
  gid_t gid = (gid_t)-101;
  mode_t mode = 0700;
  CHECK(s != NULL);
  if (!s) return;
  CHECK(filesec_set_property(s, FILESEC_MODE, &mode) == 0);
  CHECK(filesec_set_property(s, FILESEC_OWNER, &uid) == 0);
  CHECK(filesec_set_property(s, FILESEC_GROUP, &gid) == 0);
  int ok = mkdirx_np("stage", s);
  int status = errno;
  if (ok) printf("mkdirx_np returned %d errno=%d\n", ok, status);
  CHECK((errno = status, ok == 0));
  struct stat st = {0};
  if (!ok)
    CHECK(!stat("stage", &st) && S_ISDIR(st.st_mode) && st.st_uid == uid && st.st_gid == getegid() &&
          (st.st_mode & 0777) == 0700);
  ++uid;
  CHECK(filesec_set_property(s, FILESEC_OWNER, &uid) == 0);
  CHECK(mkdirx_np("wrong-owner", s) == -1 && errno == EPERM);
  CHECK(access("wrong-owner", F_OK) == -1 && errno == ENOENT);
  filesec_free(s);
}
static void verify(int fd, const char *path, int k, size_t len) {
  const char *name = keys[k];
  if (!len) {
    CHECK(getxattr(path, name, NULL, 0, 0, 0) == -1 && errno == ENOATTR);
    CHECK(fgetxattr(fd, name, NULL, 0, 0, 0) == -1 && errno == ENOATTR);
    return;
  }
  CHECK(getxattr(path, name, NULL, 0, 0, 0) == (ssize_t)len);
  CHECK(fgetxattr(fd, name, NULL, 0, 0, 0) == (ssize_t)len);
  memset(buf, 0xbd, sizeof buf);
  CHECK(getxattr(path, name, buf, len, 0, XATTR_NOFOLLOW) == (ssize_t)len && !memcmp(buf, val[k], len) &&
        buf[len] == 0xbd);
  memset(buf, 0xee, sizeof buf);
  CHECK(fgetxattr(fd, name, buf, len, 0, 0) == (ssize_t)len && !memcmp(buf, val[k], len) &&
        buf[len] == 0xee);
  CHECK(getxattr(path, name, buf, len - 1, 0, 0) == -1 && errno == ERANGE);
  CHECK(fgetxattr(fd, name, buf, len - 1, 0, 0) == -1 && errno == ERANGE);
}
static void names(int fd, const char *path, int mask) {
  size_t wanted = 0;
  for (int i = 0; i < 2; ++i)
    if (mask & (1 << i)) wanted += strlen(keys[i]) + 1;
  for (int byfd = 0; byfd <= 1; ++byfd) {
    char list[2048];
    ssize_t z = byfd ? flistxattr(fd, NULL, 0, 0) : listxattr(path, NULL, 0, 0);
    CHECK(z == (ssize_t)wanted);
    ssize_t n =
        byfd ? flistxattr(fd, list, sizeof list, 0) : listxattr(path, list, sizeof list, XATTR_NOFOLLOW);
    CHECK(n == (ssize_t)wanted);
    if (n < 0 || n > (ssize_t)sizeof list) continue;
    int seen = 0;
    for (ssize_t j = 0; j < n;) {
      size_t len = strnlen(list + j, n - j);
      if (len == (size_t)(n - j)) {
        CHECK(0);
        break;
      }
      int flag = !strcmp(list + j, keys[0]) ? 1 : !strcmp(list + j, keys[1]) ? 2 : 0;
      CHECK(flag && !(seen & flag));
      seen |= flag;
      j += (ssize_t)len + 1;
    }
    CHECK(seen == mask);
    if (wanted > 1) {
      errno = 0;
      ssize_t tooSmall = byfd ? flistxattr(fd, list, wanted - 1, 0) : listxattr(path, list, wanted - 1, 0);
      int e = errno;
      CHECK(tooSmall == -1 && e == ERANGE);
    }
  }
  CHECK(getxattr(path, "idroid.filesec", NULL, 0, 0, 0) == -1 && errno == ENOATTR);
  CHECK(fgetxattr(fd, "idroid.owner", NULL, 0, 0, 0) == -1 && errno == ENOATTR);
  acl_t acl = acl_get_fd_np(fd, ACL_TYPE_EXTENDED);
  acl_entry_t a;
  CHECK(acl != NULL && !acl_get_entry(acl, ACL_FIRST_ENTRY, &a));
  if (acl) acl_free(acl);
}
int main(int argc, char **argv) {
  if (argc != 2 || chdir("/private/tmp/data") || access("/Library/.archive-xtest", F_OK)) return 3;
  int phase = atoi(argv[1]);
  if (!phase) CHECK(chown(".", 501, 20) == 0);
  CHECK(setgid(20) == 0);
  CHECK(setuid(501) == 0);
  CHECK(geteuid() == 501 && getegid() == 20);
  for (int k = 0; k < 2; ++k)
    for (unsigned i = 0; i < Large; ++i) val[k][i] = (unsigned char)((k * 117 + (i * 31)) ^ (i / 53));
  if (!phase) mkdir_owner();
  int fd = open(phase ? "linked" : "original", phase ? O_RDWR : O_RDWR | O_CREAT | O_EXCL, 0600);
  if (fd < 0) {
    printf("FAIL file creation/reopen errno=%d\n", errno);
    return 4;
  }
  if (!phase) {
    acl_t acl = acl_copy_int_native(&entry);
    CHECK(acl != NULL);
    if (acl) {
      CHECK(!acl_set_fd_np(fd, acl, ACL_TYPE_EXTENDED));
      acl_free(acl);
    }
    names(fd, "original", 0);
    CHECK(!setxattr("original", keys[0], val[0], Large, 0, XATTR_CREATE));
    CHECK(!fsetxattr(fd, keys[1], val[1], Large, 0, XATTR_CREATE));
    CHECK(!rename("original", "renamed"));
    CHECK(!link("renamed", "linked"));
    verify(fd, "renamed", 0, Large);
    verify(fd, "linked", 1, Large);
    names(fd, "renamed", 3);
    CHECK(setxattr("linked", keys[0], val[0], Large, 0, XATTR_CREATE) == -1 && errno == EEXIST);
    CHECK(!clonefile("linked", "independent", 0));
  } else if (phase == 1) {
    verify(fd, "renamed", 0, Large);
    verify(fd, "linked", 1, Large);
    names(fd, "linked", 3);
    CHECK(!fsetxattr(fd, keys[0], val[0], Small, 0, XATTR_REPLACE));
    CHECK(!setxattr("renamed", keys[1], val[1], Small, 0, XATTR_REPLACE));
    verify(fd, "renamed", 0, Small);
    verify(fd, "linked", 1, Small);
    names(fd, "linked", 3);
    CHECK(!unlink("renamed"));
    int copy = open("independent", O_RDWR);
    CHECK(copy >= 0);
    if (copy >= 0) {
      verify(copy, "independent", 0, Large);
      verify(copy, "independent", 1, Large);
      CHECK(!fremovexattr(copy, keys[0], 0));
      CHECK(!fremovexattr(copy, keys[1], 0));
      CHECK(!close(copy));
      CHECK(!unlink("independent"));
      verify(fd, "linked", 0, Small);
      verify(fd, "linked", 1, Small);
    }
  } else if (phase == 2) {
    verify(fd, "linked", 0, Small);
    verify(fd, "linked", 1, Small);
    names(fd, "linked", 3);
    CHECK(!setxattr("linked", keys[1], val[1], Large, 0, 0));
    CHECK(!fsetxattr(fd, keys[0], val[0], Large, 0, 0));
    verify(fd, "linked", 1, Large);
    verify(fd, "linked", 0, Large);
    names(fd, "linked", 3);
    CHECK(!removexattr("linked", keys[0], 0));
    names(fd, "linked", 2);
    verify(fd, "linked", 0, 0);
    verify(fd, "linked", 1, Large);
    CHECK(!fremovexattr(fd, keys[1], 0));
    names(fd, "linked", 0);
  } else if (phase == 3) {
    verify(fd, "linked", 0, 0);
    verify(fd, "linked", 1, 0);
    names(fd, "linked", 0);
    CHECK(fremovexattr(fd, keys[0], 0) == -1 && errno == ENOATTR);
    CHECK(removexattr("linked", keys[1], 0) == -1 && errno == ENOATTR);
    CHECK(!unlink("linked"));
  } else
    return 5;
  CHECK(close(fd) == 0);
  printf("stage=%d euid=%u egid=%u assertions=%d failures=%d\n", phase, geteuid(), getegid(), checks,
         failures);
  return failures != 0;
}

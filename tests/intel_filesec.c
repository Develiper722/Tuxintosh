// SPDX-License-Identifier: GPL-3.0-or-later
// Tuxintosh Intel macOS regression, following the Drive metadata case in
// https://github.com/tiann/iDroid/pull/5079. No account or network is needed.
// Build and run inside a disposable Intel macOS guest with Command Line Tools.
//   cc -std=c11 -D_DARWIN_C_SOURCE -Wall -Wextra -Werror tests/intel_filesec.c -o intel_filesec
//   ./intel_filesec
// These checks cover ACL metadata round trips, not permission enforcement.
// They need libSystem and a writable guest data volume with xattr support.
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/acl.h>
#include <sys/attr.h>
#include <sys/clonefile.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

static int checks;
#define CHECK(x)                                                                                        \
  do {                                                                                                  \
    errno = 0;                                                                                          \
    checks++;                                                                                           \
    if (!(x)) {                                                                                         \
      fprintf(stderr, "FAIL line %d %s errno=%d\n", __LINE__, #x, errno);                               \
      goto cleanup;                                                                                     \
    }                                                                                                   \
  } while (0)

static struct attrlist attr = {.bitmapcount = ATTR_BIT_MAP_COUNT,
                               .commonattr = ATTR_CMN_EXTENDED_SECURITY};

// Synthetic principal with one deny-delete entry in a Darwin kauth_filesec record.
struct entry {
  uint8_t id[16];
  uint32_t kind, mask;
};
struct record {
  uint32_t magic;
  uint8_t owner_group[32];
  uint32_t count, flags;
  struct entry entries[ACL_MAX_ENTRIES];
};
struct arg {
  attrreference_t ref;
  struct record acl;
};
enum {
  header = offsetof(struct record, entries),
  one_entry = header + sizeof(struct entry),
  prefix = offsetof(struct arg, acl)
};
_Static_assert(header == 44 && one_entry == 68 && prefix == 8, "Darwin filesec layout");
static struct arg a = {{prefix, one_entry},
                       {0x012cc16d, {0}, 1, 0, {{{0x42, 0x43, 0x44}, ACL_EXTENDED_DENY, ACL_DELETE}}}};

static int readback(const char* path, int fd, size_t len) {
  struct {
    uint32_t size;
    attrreference_t ref;
    struct record acl;
  } result = {0};
  int r = fd == -1 ? getattrlist(path, &attr, &result, sizeof result, FSOPT_NOFOLLOW)
                   : fgetattrlist(fd, &attr, &result, sizeof result, 0);
  return !r && result.size == sizeof result.size + prefix + len &&
         result.ref.attr_length == len &&
         (!len || (result.ref.attr_dataoffset == prefix && !memcmp(&result.acl, &a.acl, len)));
}

static int has_delete(acl_t list) {
  if (!list) return 0;
  acl_entry_t e;
  acl_permset_t p;
  int ok = !acl_get_entry(list, ACL_FIRST_ENTRY, &e) && !acl_get_permset(e, &p) &&
           acl_get_perm_np(p, ACL_DELETE) == 1;
  acl_free(list);
  return ok;
}

int main(void) {
  char temp[] = "/private/tmp/tuxintosh-filesec.XXXXXXXX";
  if (!mkdtemp(temp)) {
    perror("mkdtemp");
    return 2;
  }
  if (chdir(temp)) {
    perror("chdir");
    rmdir(temp);
    return 2;
  }
  int status = 1, event = -1, extended = -1;
  acl_t list = NULL;
  filesec_t sec = NULL;
  int fd = open("file", O_CREAT | O_RDWR | O_EXCL, 0600);
  CHECK(fd != -1);
  CHECK(!setattrlist("file", &attr, &a, prefix + one_entry, 0));
  CHECK(readback("file", -1, one_entry));
  CHECK(readback(NULL, fd, one_entry));
  CHECK(!rename("file", "saved"));
  CHECK(readback(NULL, fd, one_entry));
  CHECK(readback("saved", -1, one_entry));

  // A clone inherits the ACL only when explicitly requested.
  CHECK(!mkdir("domain", 0700));
  CHECK(!setattrlist("domain", &attr, &a, prefix + one_entry, 0));
  CHECK(readback("domain", -1, one_entry));
  CHECK(!clonefile("domain", "mirror", CLONE_ACL));
  CHECK(readback("mirror", -1, one_entry));
  CHECK(!clonefile("saved", "plain", 0));
  CHECK(readback("plain", -1, 0));
  CHECK(!clonefile("saved", "kept", CLONE_ACL));
  CHECK(readback("kept", -1, one_entry));
  CHECK(!symlink("saved", "alias"));
  CHECK(readback("alias", -1, 0));
  CHECK(setattrlist("alias", &attr, &a, prefix + one_entry, FSOPT_NOFOLLOW) == -1);
  CHECK(readback("saved", -1, one_entry));

  // Malformed and forbidden writes preserve the previous record.
  a.acl.count = ACL_MAX_ENTRIES + 1;
  CHECK(fsetattrlist(fd, &attr, &a, prefix + one_entry, 0) == -1 && errno == EINVAL);
  a.acl.count = 1;
  CHECK(fsetattrlist(fd, &attr, &a, prefix + one_entry - 1, 0) == -1 && errno == EINVAL);
  CHECK(readback(NULL, fd, one_entry));
  CHECK(!fchflags(fd, UF_IMMUTABLE));
  CHECK(fsetattrlist(fd, &attr, &a, prefix + one_entry, 0) == -1 && errno == EPERM);
  CHECK(!fchflags(fd, 0));
  CHECK(setxattr("saved", "idroid.filesec", &a, prefix + one_entry, 0, 0) == -1);

  // Exercise the maximum supported ACL, an empty ACL and the no-ACL sentinel.
  a.acl.count = ACL_MAX_ENTRIES;
  a.ref.attr_length = sizeof a.acl;
  for (int i = 1; i < ACL_MAX_ENTRIES; i++) {
    a.acl.entries[i] = a.acl.entries[0];
    a.acl.entries[i].id[5] = i;
  }
  CHECK(!fsetattrlist(fd, &attr, &a, sizeof a, 0));
  CHECK(readback(NULL, fd, sizeof a.acl));
  a.acl.count = 0;
  a.ref.attr_length = header;
  CHECK(!fsetattrlist(fd, &attr, &a, prefix + header, 0));
  CHECK(readback(NULL, fd, header));
  a.acl.count = UINT32_MAX;
  CHECK(!fsetattrlist(fd, &attr, &a, prefix + header, 0));
  CHECK(readback(NULL, fd, 0));

  // Exercise libSystem extended stat, chmod and creation calls.
  a.acl.count = 1;
  a.ref.attr_length = one_entry;
  list = acl_copy_int_native(&a.acl);
  CHECK(list != NULL);
  CHECK(!acl_set_fd_np(fd, list, ACL_TYPE_EXTENDED));
  CHECK(has_delete(acl_get_fd_np(fd, ACL_TYPE_EXTENDED)));
  CHECK(has_delete(acl_get_file("saved", ACL_TYPE_EXTENDED)));
  CHECK(!acl_set_file("domain", ACL_TYPE_EXTENDED, list));
  CHECK(has_delete(acl_get_file("domain", ACL_TYPE_EXTENDED)));
  sec = filesec_init();
  mode_t mode = 0700;
  CHECK(sec != NULL);
  CHECK(!filesec_set_property(sec, FILESEC_MODE, &mode));
  CHECK(!filesec_set_property(sec, FILESEC_ACL, &list));
  CHECK(!mkdirx_np("newdir", sec));
  CHECK(has_delete(acl_get_file("newdir", ACL_TYPE_EXTENDED)));
  extended = openx_np("newfile", O_CREAT | O_EXCL | O_RDWR, sec);
  CHECK(extended != -1);
  CHECK(has_delete(acl_get_file("newfile", ACL_TYPE_EXTENDED)));
  mode = 0500;
  CHECK(!filesec_set_property(sec, FILESEC_MODE, &mode));
  CHECK(!mkdirx_np("locked", sec));
  CHECK(has_delete(acl_get_file("locked", ACL_TYPE_EXTENDED)));
  struct stat st;
  CHECK(!stat("locked", &st) && (st.st_mode & 0777) == 0500 && st.st_uid == geteuid());

  event = open("saved", O_EVTONLY);
  CHECK(event >= 0);
  CHECK(has_delete(acl_get_fd_np(event, ACL_TYPE_EXTENDED)));
  CHECK(!acl_set_fd_np(event, list, ACL_TYPE_EXTENDED));
  CHECK(!rename("saved", "moved"));
  CHECK(has_delete(acl_get_fd_np(event, ACL_TYPE_EXTENDED)));
  CHECK(has_delete(acl_get_file("moved", ACL_TYPE_EXTENDED)));
  CHECK(!fchflags(fd, UF_APPEND));
  CHECK(acl_set_fd_np(fd, list, ACL_TYPE_EXTENDED) == -1 && errno == EPERM);
  CHECK(!fchflags(fd, 0));
  CHECK(has_delete(acl_get_fd_np(fd, ACL_TYPE_EXTENDED)));
  CHECK(!clonefile("locked", "lockedCopy", CLONE_ACL));
  CHECK(has_delete(acl_get_file("lockedCopy", ACL_TYPE_EXTENDED)));
  CHECK(!stat("lockedCopy", &st) && (st.st_mode & 0777) == 0500);
  struct attrlist mixed = attr;
  mixed.commonattr |= ATTR_CMN_UUID;
  CHECK(fsetattrlist(fd, &mixed, &a, prefix + one_entry, 0) == -1 && errno == EINVAL);
  CHECK(has_delete(acl_get_fd_np(fd, ACL_TYPE_EXTENDED)));

  status = 0;
cleanup:
  if (sec) filesec_free(sec);
  if (list) acl_free(list);
  if (extended >= 0) close(extended);
  if (event >= 0) close(event);
  if (fd >= 0) {
    fchflags(fd, 0);
    close(fd);
  }
  // Only remove the names created inside this private scratch directory.
  const char* files[] = {"alias", "file", "saved", "moved", "plain", "kept", "newfile", NULL};
  const char* dirs[] = {"domain", "mirror", "newdir", "locked", "lockedCopy", NULL};
  for (int i = 0; files[i]; ++i) unlink(files[i]);
  for (int i = 0; dirs[i]; ++i) rmdir(dirs[i]);
  if (chdir("/") || rmdir(temp)) {
    perror("scratch cleanup");
    return 2;
  }
  if (!status) printf("PASS %d file metadata checks\n", checks);
  return status;
}

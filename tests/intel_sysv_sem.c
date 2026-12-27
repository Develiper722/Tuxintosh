// SPDX-License-Identifier: GPL-3.0-or-later
// Run in an isolated Intel macOS guest. Uses a temporary file only for ftok.
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/sem.h>
#include <sys/wait.h>
#include <unistd.h>

_Static_assert(sizeof(struct semid_ds) == 72 && offsetof(struct semid_ds, sem_ctime) == 44,
               "expected Darwin LP64 semaphore layout");

#define CHECK(expr) do { \
  errno = 0; \
  if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s (errno %d)\n", __LINE__, #expr, errno); \
    goto cleanup; \
  } \
} while (0)

static int wait_for(int id, int cmd) {
  for (int i = 0; i < 2000; ++i) {
    int count = semctl(id, 0, cmd);
    if (count == 1) return 1;
    if (count == -1) return 0;
    usleep(1000);
  }
  return 0;
}

int main(void) {
  int id = -1, result = 1, status = 0;
  char name[] = "/private/tmp/sem-test.XXXXXX";
  int fd = mkstemp(name);
  CHECK(fd >= 0);
  key_t key = ftok(name, 42);
  CHECK(key != (key_t)-1 && key != IPC_PRIVATE);
  CHECK((id = semget(key, 2, IPC_CREAT | IPC_EXCL | 0600)) >= 0);
  CHECK(semget(key, 1, 0600) == id);
  CHECK(semget(key, 2, IPC_CREAT | IPC_EXCL | 0600) == -1 && errno == EEXIST);
  CHECK(semget(key, 3, 0600) == -1 && errno == EINVAL);
  struct semid_ds info;
  CHECK(semctl(id, 0, IPC_STAT, (union semun){.buf=&info}) == 0);
  CHECK(info.sem_nsems == 2 && info.sem_perm.uid == geteuid() && info.sem_ctime > 0);
  info.sem_perm.mode = 0640;
  CHECK(semctl(id, 0, IPC_SET, (union semun){.buf=&info}) == 0);
  CHECK(semctl(id, 0, IPC_STAT, (union semun){.buf=&info}) == 0);
  CHECK((info.sem_perm.mode & 0777) == 0640);
  unsigned short values[2] = {1, 0};
  CHECK(semctl(id, 0, SETALL, (union semun){.array=values}) == 0);
  struct sembuf bad[] = {{0, -1, SEM_UNDO}, {1, -1, IPC_NOWAIT}};
  CHECK(semop(id, bad, 2) == -1 && errno == EAGAIN);
  CHECK(semctl(id, 0, GETVAL) == 1);
  struct sembuf ops[] = {{0, -1, 0}, {0, 0, 0}, {1, 2, 0}};
  CHECK(semop(id, ops, 3) == 0);
  CHECK(semctl(id, 0, GETALL, (union semun){.array=values}) == 0);
  CHECK(values[0] == 0 && values[1] == 2);
  CHECK(semctl(id, 1, GETPID) == getpid());
  CHECK(semctl(id, 1, SETVAL, (union semun){.val=32768}) == -1 && errno == ERANGE);
  CHECK(semctl(id, 1, GETVAL) == 2);

  pid_t child = fork();
  CHECK(child >= 0);
  if (!child) {
    struct sembuf take = {0, -1, SEM_UNDO};
    _exit(semop(id, &take, 1) == 0 && semctl(id, 0, GETVAL) == 0 ? 0 : 2);
  }
  CHECK(wait_for(id, GETNCNT));
  CHECK(semctl(id, 0, SETVAL, (union semun){.val=1}) == 0);
  CHECK(waitpid(child, &status, 0) == child && status == 0);
  CHECK(semctl(id, 0, GETVAL) == 1);
  CHECK(semctl(id, 0, GETNCNT) == 0);

  child = fork();
  CHECK(child >= 0);
  if (!child) {
    struct sembuf zero = {0, 0, 0};
    _exit(semop(id, &zero, 1) == -1 && errno == EIDRM ? 0 : 3);
  }
  CHECK(wait_for(id, GETZCNT));
  int old = id;
  CHECK(semctl(id, 0, IPC_RMID) == 0);
  CHECK((id = semget(key, 1, IPC_CREAT | IPC_EXCL | 0600)) >= 0);
  CHECK(id >= 0 && id != old);
  CHECK(waitpid(child, &status, 0) == child && status == 0);
  CHECK(semctl(old, 0, GETVAL) == -1 && errno == EINVAL);
  CHECK(semctl(id, 0, GETVAL) == 0);
  result = 0;
cleanup:
  if (id >= 0 && semctl(id, 0, IPC_RMID) != 0) result = 2;
  if (fd >= 0) { close(fd); unlink(name); }
  if (!result) puts("PASS Darwin SysV IPC keys, control, vectors, waits, undo and removal");
  return result;
}

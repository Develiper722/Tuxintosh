// SPDX-License-Identifier: GPL-3.0-or-later
// Run as a standalone program in a disposable Intel Darwin guest.
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

_Static_assert(sizeof(siginfo_t) == 104, "Darwin LP64 siginfo");
#define CHECK(expr) do { \
  errno = 0; \
  if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s (errno %d)\n", __LINE__, #expr, errno); \
    return 1; \
  } \
} while (0)

static pid_t paused_child(int* release) {
  int fds[2];
  if (pipe(fds)) return -1;
  pid_t pid = fork();
  if (!pid) {
    char byte;
    close(fds[1]);
    _exit(read(fds[0], &byte, 1) == 1 ? 47 : 3);
  }
  close(fds[0]);
  *release = fds[1];
  return pid;
}

int main(void) {
  siginfo_t si;
  int release, st;
  const int flags = WEXITED | WNOHANG | WNOWAIT;
  CHECK(waitid(P_ALL, 0, &si, flags) == -1 && errno == ECHILD);
  CHECK(waitid(P_ALL, 0, &si, WNOWAIT) == -1 && errno == EINVAL);
  CHECK(waitid((idtype_t)42, 0, &si, WEXITED) == -1 && errno == EINVAL);
  pid_t pid = paused_child(&release);
  CHECK(pid > 0);
  memset(&si, 0xab, sizeof si);
  CHECK(waitid(P_ALL, 0, &si, flags) == 0 && !si.si_pid && !si.si_signo);
  CHECK(waitid(P_PID, pid, &si, flags) == 0 && !si.si_pid);
  CHECK(waitid(P_PGID, getpgrp(), &si, flags) == 0 && !si.si_pid);
  CHECK(waitid(P_PGID, pid, &si, flags) == -1 && errno == ECHILD);
  CHECK(write(release, "x", 1) == 1);
  close(release);
  CHECK(waitid(P_PID, pid, &si, WEXITED | WNOWAIT) == 0);
  CHECK(si.si_signo == SIGCHLD && si.si_pid == pid && si.si_code == CLD_EXITED);
  CHECK(si.si_uid == getuid() && si.si_status == 47);
  memset(&si, 0, sizeof si);
  CHECK(waitid(P_ALL, 0, &si, flags) == 0 && si.si_pid == pid && si.si_status == 47);
  CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 47);
  CHECK(waitid(P_PID, pid, &si, flags) == -1 && errno == ECHILD);

  pid = paused_child(&release);
  CHECK(pid > 0 && setpgid(pid, pid) == 0);
  CHECK(write(release, "x", 1) == 1);
  close(release);
  CHECK(waitid(P_PGID, pid, &si, WEXITED | WNOWAIT) == 0 && si.si_pid == pid);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  CHECK(syscall(SYS_waitid_nocancel, P_PID, pid, &si, WEXITED) == 0);
#pragma clang diagnostic pop
  CHECK(si.si_pid == pid && si.si_status == 47 && si.si_code == CLD_EXITED);
  CHECK(waitpid(pid, &st, WNOHANG) == -1 && errno == ECHILD);

  pid = paused_child(&release);
  CHECK(pid > 0 && kill(pid, SIGSTOP) == 0);
  CHECK(waitid(P_PID, pid, &si, WSTOPPED) == 0);
  CHECK(si.si_code == CLD_STOPPED && si.si_status == SIGSTOP && si.si_pid == pid);
  CHECK(kill(pid, SIGCONT) == 0);
  CHECK(waitid(P_PID, pid, &si, WCONTINUED) == 0);
  CHECK(si.si_code == CLD_CONTINUED && si.si_status == SIGCONT && si.si_pid == pid);
  CHECK(kill(pid, SIGKILL) == 0);
  CHECK(waitid(P_ALL, 0, &si, WEXITED) == 0);
  CHECK(si.si_code == CLD_KILLED && si.si_status == SIGKILL && si.si_pid == pid);
  close(release);
  CHECK(waitid(P_ALL, 0, &si, flags) == -1 && errno == ECHILD);
  puts("PASS waitid SIGCHLD, nohang, nowait, nocancel, PID/group/all, stop, continue, kill and reap");
  return 0;
}

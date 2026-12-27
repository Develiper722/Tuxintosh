// SPDX-License-Identifier: GPL-3.0-or-later
// Run in an isolated Intel Darwin guest. Only the two test PIDs and their
// ephemeral IPv4 loopback endpoints are queried. No external connection.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define MUST(expr) do { \
  if (!(expr)) { dprintf(2, "FAIL %d: %s errno=%d\n", __LINE__, #expr, errno); _exit(2); } \
} while (0)

struct endpoint {
  pid_t owner;
  int fd;
  uint16_t local, remote;
};

static uint16_t local_port(int fd) {
  struct sockaddr_in addr = {0};
  socklen_t len = sizeof addr;
  MUST(!getsockname(fd, (struct sockaddr*)&addr, &len));
  MUST(addr.sin_family == AF_INET && addr.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
  MUST(addr.sin_port);
  return ntohs(addr.sin_port);
}

static int libproc_check(struct endpoint e, int open) {
  struct proc_fdinfo list[128];
  struct socket_fdinfo info = {0};
  errno = 0;
  int need = proc_pidinfo(e.owner, PROC_PIDLISTFDS, 0, NULL, 0);
  int size_error = errno;
  errno = 0;
  int n = proc_pidinfo(e.owner, PROC_PIDLISTFDS, 0, list, sizeof list);
  int list_error = errno, hits = 0;
  if (n > 0 && n <= (int)sizeof list) {
    for (size_t i = 0; i < (size_t)n / sizeof *list; ++i)
      if (list[i].proc_fd == e.fd && list[i].proc_fdtype == PROX_FDTYPE_SOCKET) ++hits;
  }
  errno = 0;
  int bytes = proc_pidfdinfo(e.owner, e.fd, PROC_PIDFDSOCKETINFO, &info, sizeof info);
  int fd_error = errno;
  const struct socket_info* s = &info.psi;
  const struct tcp_sockinfo* tcp = &s->soi_proto.pri_tcp;
  const struct in_sockinfo* ip = &tcp->tcpsi_ini;
  int ok = need >= n && n > 0 && n <= (int)sizeof list && !(n % sizeof *list) && hits == open;
  if (open) {
    ok &= bytes == sizeof info && s->soi_family == AF_INET && s->soi_type == SOCK_STREAM &&
          s->soi_protocol == IPPROTO_TCP && s->soi_kind == SOCKINFO_TCP &&
          tcp->tcpsi_state == TSI_S_ESTABLISHED && (ip->insi_vflag & INI_IPV4) &&
          ip->insi_laddr.ina_46.i46a_addr4.s_addr == htonl(INADDR_LOOPBACK) &&
          ip->insi_faddr.ina_46.i46a_addr4.s_addr == htonl(INADDR_LOOPBACK) &&
          ntohs(ip->insi_lport) == e.local && ntohs(ip->insi_fport) == e.remote;
  } else {
    ok &= bytes <= 0 && (fd_error == EBADF || fd_error == ENOENT || fd_error == ENOTSOCK);
  }
  printf("%s libproc %s pid=%d fd=%d list=%d/%d errors=%d,%d hits=%d socket=%d error=%d "
         "family=%d protocol=%d kind=%d state=%d ports=%u->%u expected=%u->%u\n",
         ok ? "PASS" : "FAIL", open ? "open" : "closed", e.owner, e.fd, n, need, list_error,
         size_error, hits, bytes, fd_error, s->soi_family, s->soi_protocol, s->soi_kind,
         tcp->tcpsi_state, ntohs(ip->insi_lport), ntohs(ip->insi_fport), e.local, e.remote);
  return ok;
}

static int lsof_check(struct endpoint e, int open) {
  int output[2], status;
  pid_t task;
  char pid[24], filter[64], expected[96], text[4096];
  MUST(e.owner > 0 && e.local && e.remote);
  snprintf(pid, sizeof pid, "%d", e.owner);
  snprintf(filter, sizeof filter, "-i4TCP@127.0.0.1:%u", e.local);
  snprintf(expected, sizeof expected, "127.0.0.1:%u->127.0.0.1:%u", e.local, e.remote);
  char* args[] = {"/usr/sbin/lsof", "-nP", "-a", "-p", pid, filter, "-Fpfn", NULL};
  char* env[] = {"PATH=/usr/bin:/bin:/usr/sbin", "HOME=/var/root", "LC_ALL=C", NULL};
  MUST(pipe(output) == 0);
  posix_spawn_file_actions_t actions;
  MUST(!posix_spawn_file_actions_init(&actions));
  MUST(!posix_spawn_file_actions_addclose(&actions, output[0]));
  MUST(!posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO));
  MUST(!posix_spawn_file_actions_addclose(&actions, output[1]));
  int error = posix_spawn(&task, args[0], &actions, NULL, args, env);
  if (error) dprintf(2, "FAIL starting lsof, error=%d\n", error);
  MUST(!error);
  posix_spawn_file_actions_destroy(&actions);
  close(output[1]);
  size_t len = 0;
  for (;;) {
    MUST(len < sizeof(text) - 1);
    ssize_t n = read(output[0], text + len, sizeof(text) - len - 1);
    if (n < 0 && errno == EINTR) continue;
    MUST(n >= 0);
    if (!n) break;
    len += n;
  }
  close(output[0]);
  text[len] = 0;
  MUST(waitpid(task, &status, 0) == task && WIFEXITED(status));
  int seen_pid = 0, seen_fd = 0, matches = 0;
  char* save = NULL;
  for (char* line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
    if (*line == 'p') {
      seen_pid = !strcmp(line + 1, pid);
      MUST(seen_pid);
      seen_fd = 0;
    } else if (*line == 'f') {
      seen_fd = atoi(line + 1) == e.fd;
    } else if (*line == 'n' && seen_pid && seen_fd && !strcmp(line + 1, expected)) ++matches;
  }
  int ok = open ? WEXITSTATUS(status) == 0 && matches == 1 : WEXITSTATUS(status) == 1 && len == 0;
  printf("%s lsof %s pid=%d fd=%d %s status=%d bytes=%zu matches=%d\n",
         ok ? "PASS" : "FAIL", open ? "open" : "closed", e.owner, e.fd, expected,
         WEXITSTATUS(status), len, matches);
  return ok;
}

int main(void) {
  setbuf(stdout, NULL);
  int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  MUST(listener >= 0);
  struct sockaddr_in addr = {
    .sin_len = sizeof addr, .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)
  };
  MUST(!bind(listener, (struct sockaddr*)&addr, sizeof addr) && !listen(listener, 1));
  uint16_t server_port = local_port(listener);
  // An independent listener must survive closing the connected pair in both
  // processes. This also verifies fork inherits an existing socket record.
  int other = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  MUST(other >= 0 && !bind(other, (struct sockaddr*)&addr, sizeof addr) && !listen(other, 1));
  int other_port = local_port(other);
  MUST(other_port != server_port && !fcntl(other, F_SETFD, FD_CLOEXEC));
  addr.sin_port = htons(server_port);
  int report[2], command[2];
  MUST(!pipe(report) && !pipe(command));
  pid_t child = fork();
  MUST(child >= 0);
  char token;
  struct endpoint peer;
  if (!child) {
    close(report[0]); close(command[1]); close(listener);
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    MUST(fd >= 0 && !connect(fd, (struct sockaddr*)&addr, sizeof addr));
    peer = (struct endpoint){getpid(), fd, local_port(fd), server_port};
    MUST(write(report[1], &peer, sizeof peer) == sizeof peer);
    MUST(read(command[0], &token, 1) == 1);
    MUST(!close(fd));
    MUST(write(report[1], "c", 1) == 1);
    MUST(read(command[0], &token, 1) == 1);
    _exit(0);
  }
  close(report[1]); close(command[0]);
  MUST(read(report[0], &peer, sizeof peer) == sizeof peer && peer.owner == child);
  int accepted = accept(listener, NULL, NULL);
  MUST(accepted >= 0 && local_port(accepted) == server_port);
  close(listener);
  MUST(!fcntl(accepted, F_SETFD, FD_CLOEXEC));
  MUST(!fcntl(report[0], F_SETFD, FD_CLOEXEC) && !fcntl(command[1], F_SETFD, FD_CLOEXEC));
  struct endpoint server = {getpid(), accepted, server_port, peer.local};
  int ok = libproc_check(server, 1);
  ok &= libproc_check(peer, 1);
  ok &= lsof_check(server, 1);
  ok &= lsof_check(peer, 1);
  MUST(!close(accepted) && write(command[1], "c", 1) == 1 && read(report[0], &token, 1) == 1);
  ok &= libproc_check(server, 0);
  ok &= libproc_check(peer, 0);
  ok &= lsof_check(server, 0);
  ok &= lsof_check(peer, 0);
  for (int i = 0; i < 2; ++i) {
    struct socket_fdinfo si = {0};
    MUST(proc_pidfdinfo(i ? child : getpid(), other, PROC_PIDFDSOCKETINFO, &si, sizeof si) == sizeof si);
    MUST(si.psi.soi_proto.pri_tcp.tcpsi_state == TSI_S_LISTEN);
    MUST(ntohs(si.psi.soi_proto.pri_tcp.tcpsi_ini.insi_lport) == other_port);
  }
  MUST(!close(other));
  MUST(write(command[1], "q", 1) == 1);
  int status;
  MUST(waitpid(child, &status, 0) == child && status == 0);
  close(command[1]); close(report[0]);
  return ok ? 0 : 1;
}

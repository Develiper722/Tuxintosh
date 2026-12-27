// SPDX-License-Identifier: GPL-3.0-or-later
// Run by absolute path in an isolated Intel macOS guest. Exercise interrupted
// kernel waits other than Mach receives during a multithreaded exec.
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(expr) do { \
  if (!(expr)) { dprintf(2, "FAIL line %d: %s\n", __LINE__, #expr); _exit(1); } \
} while (0)

static _Atomic int started;
static sem_t* gate;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t condition = PTHREAD_COND_INITIALIZER;

static void* blocked_sem(void* unused) {
  (void)unused;
  ++started;
  for (;;) CHECK(sem_wait(gate) == -1 && errno == EINTR);
}

static void* blocked_signal(void* unused) {
  (void)unused;
  sigset_t mask;
  sigemptyset(&mask);
  ++started;
  for (;;) CHECK(sigsuspend(&mask) == -1 && errno == EINTR);
}

static void* blocked_condition(void* unused) {
  (void)unused;
  struct timespec deadline;
  CHECK(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
  deadline.tv_sec += 30;
  CHECK(pthread_mutex_lock(&lock) == 0);
  ++started;
  for (;;) CHECK(pthread_cond_timedwait(&condition, &lock, &deadline) == 0);
}

static void idle(void* unused) {
  (void)unused;
  ++started;
}

int main(int argc, char** argv) {
  if (argc == 2) {
    CHECK(getpid() == atoi(argv[1]));
    puts("PASS exec retired semaphore, signal, condition and dispatch waiters");
    return 0;
  }
  CHECK(argc == 1 && argv[0][0] == '/');
  char name[32], pid[32];
  snprintf(name, sizeof name, "/tux-exec-%d", getpid());
  gate = sem_open(name, O_CREAT | O_EXCL, 0600, 0);
  CHECK(gate != SEM_FAILED && sem_unlink(name) == 0);
  pthread_t threads[3];
  CHECK(pthread_create(&threads[0], NULL, blocked_sem, NULL) == 0);
  CHECK(pthread_create(&threads[1], NULL, blocked_signal, NULL) == 0);
  CHECK(pthread_create(&threads[2], NULL, blocked_condition, NULL) == 0);
  dispatch_async_f(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), NULL, idle);
  for (int i = 0; i < 2000 && started != 4; ++i) usleep(1000);
  CHECK(started == 4);
  usleep(30000);  // Allow the async callback to return and its worker to park.
  snprintf(pid, sizeof pid, "%d", getpid());
  char* args[] = {argv[0], pid, NULL};
  char* env[] = {"PATH=/usr/bin:/bin", NULL};
  execve(argv[0], args, env);
  perror("execve");
  return 2;
}

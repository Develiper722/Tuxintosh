// SPDX-License-Identifier: GPL-3.0-or-later
// Intel Darwin guest test. Run using an absolute path to this executable.
// The original receiver must never consume a message sent by the new image.
#include <mach/mach.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define REQUIRE(expr) do { \
  if (!(expr)) { \
    dprintf(2, "FAIL line %d: %s\n", __LINE__, #expr); \
    _exit(1); \
  } \
} while (0)

enum { READY = 171, AFTER_EXEC = 172 };
typedef union {
  mach_msg_header_t head;
  unsigned char bytes[256];
} Message;
static mach_port_t ready, inbox;

static mach_port_t port(void) {
  mach_port_t name;
  REQUIRE(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &name) == KERN_SUCCESS);
  return name;
}

static mach_msg_header_t message(mach_port_t dest, mach_msg_id_t id) {
  return (mach_msg_header_t){
    .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0),
    .msgh_size = sizeof(mach_msg_header_t), .msgh_remote_port = dest, .msgh_id = id
  };
}

static void receive(mach_port_t name, mach_msg_id_t id) {
  Message buf = {0};
  REQUIRE(mach_msg(&buf.head, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof buf,
                   name, 1500, MACH_PORT_NULL) == MACH_MSG_SUCCESS);
  REQUIRE(buf.head.msgh_id == id);
}

static void* old_receiver(void* unused) {
  (void)unused;
  // A single send/receive trap gives the main thread a rendezvous before
  // exec. The receive destination lives on this thread's old guest stack.
  Message buf = {.head = message(ready, READY)};
  mach_msg_return_t kr = mach_msg(&buf.head, MACH_SEND_MSG | MACH_RCV_MSG,
                                  sizeof(buf.head), sizeof buf, inbox, 0, MACH_PORT_NULL);
  dprintf(2, "FAIL receiver survived exec, mach_msg returned %d\n", kr);
  _exit(2);
}

static void* new_receiver(void* unused) {
  (void)unused;
  receive(inbox, AFTER_EXEC);
  return NULL;
}

int main(int argc, char** argv) {
  pthread_t thread;
  if (argc == 1) {
    REQUIRE(argv[0][0] == '/');
    ready = port();
    inbox = port();
    REQUIRE(pthread_create(&thread, NULL, old_receiver, NULL) == 0);
    receive(ready, READY);
    char name[32], pid[32];
    snprintf(name, sizeof name, "%u", inbox);
    snprintf(pid, sizeof pid, "%d", getpid());
    char* args[] = {argv[0], name, pid, NULL};
    char* env[] = {"PATH=/usr/bin:/bin", NULL};
    execve(argv[0], args, env);
    perror("execve");
    return 3;
  }
  REQUIRE(argc == 3 && getpid() == atoi(argv[2]));
  inbox = (mach_port_t)strtoul(argv[1], NULL, 10);
  mach_msg_header_t msg = message(inbox, AFTER_EXEC);
  REQUIRE(mach_msg(&msg, MACH_SEND_MSG, sizeof msg, 0, MACH_PORT_NULL,
                   0, MACH_PORT_NULL) == MACH_MSG_SUCCESS);
  // Give a stale waiter the first opportunity to consume the queued message.
  usleep(30000);
  REQUIRE(pthread_create(&thread, NULL, new_receiver, NULL) == 0);
  REQUIRE(pthread_join(thread, NULL) == 0);
  REQUIRE(mach_port_mod_refs(mach_task_self(), inbox, MACH_PORT_RIGHT_RECEIVE, -1) == KERN_SUCCESS);
  puts("PASS exec retired the old Mach receiver and preserved its port");
  return 0;
}

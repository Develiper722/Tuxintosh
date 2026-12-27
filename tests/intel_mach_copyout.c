// SPDX-License-Identifier: GPL-3.0-or-later
// Run on an isolated Intel macOS guest. No services or account are required.
// cc -Wall -Wextra tests/intel_mach_copyout.c -o copyout && ./copyout
#include <assert.h>
#include <mach/mach.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static mach_port_t create_port(void) {
  mach_port_t port;
  assert(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS);
  assert(mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS);
  return port;
}

static void check_send_refs(mach_port_t port, unsigned expected) {
  mach_port_urefs_t refs;
  assert(mach_port_get_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, &refs) == KERN_SUCCESS);
  assert(refs == expected);
}

typedef struct {
  mach_msg_header_t head;
  mach_msg_body_t body;
  mach_msg_port_descriptor_t port;
  mach_msg_ool_descriptor_t data;
  mach_msg_ool_ports_descriptor_t names;
  char payload[600];  // exercise the larger inline path too
} Packet;

static void enqueue(mach_port_t port, mach_port_t carried) {
  Packet p = {0};
  p.head.msgh_id = 42;
  p.head.msgh_bits = MACH_MSGH_BITS_COMPLEX | MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_COPY_SEND);
  p.head.msgh_size = sizeof p;
  p.head.msgh_remote_port = port;
  p.head.msgh_local_port = carried;
  p.body.msgh_descriptor_count = 3;
  p.port.name = carried;
  p.port.disposition = MACH_MSG_TYPE_COPY_SEND;
  p.port.type = MACH_MSG_PORT_DESCRIPTOR;
  char body[] = "receipt";
  p.data.address = body;
  p.data.size = sizeof body;
  p.data.copy = MACH_MSG_VIRTUAL_COPY;
  p.data.type = MACH_MSG_OOL_DESCRIPTOR;
  mach_port_t names[] = {carried, carried};
  p.names.address = names;
  p.names.count = 2;
  p.names.copy = MACH_MSG_VIRTUAL_COPY;
  p.names.type = MACH_MSG_OOL_PORTS_DESCRIPTOR;
  p.names.disposition = MACH_MSG_TYPE_COPY_SEND;
  memset(p.payload, 0x62, sizeof p.payload);
  assert(mach_msg(&p.head, MACH_SEND_MSG, sizeof p, 0, 0, 0, 0) == MACH_MSG_SUCCESS);
}

static mach_msg_return_t receive(mach_port_t p, void* buf, unsigned cap, unsigned opts) {
  return mach_msg(buf, MACH_RCV_MSG | MACH_RCV_TIMEOUT | opts, 0, cap, p, 0, MACH_PORT_NULL);
}

int main(void) {
  size_t page = (size_t)getpagesize();
  char* mem = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  assert(mem != MAP_FAILED);
  assert(mprotect(mem + page, page, PROT_READ) == 0);
  mach_port_t port = create_port(), carried = create_port();
  Packet* delivered = (Packet*)mem;
  // A normal receive consumes the message even when the destination is lost.
  // Include a valid header with an inaccessible body and a trailer-only fault.
  const size_t offsets[] = {page, page - 32, page - sizeof(Packet)};
  for (unsigned i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
    enqueue(port, carried);
    assert(receive(port, mem + offsets[i], (unsigned)page, 0) == MACH_RCV_INVALID_DATA);
    assert(receive(port, mem, (unsigned)page, 0) == MACH_RCV_TIMED_OUT);
    check_send_refs(carried, 1);
    check_send_refs(port, 1);
  }
  // A failed LARGE notification must leave the original message available for retry.
  enqueue(port, carried);
  assert(receive(port, mem + page, 32, MACH_RCV_LARGE) == MACH_RCV_INVALID_DATA);
  assert(receive(port, mem, 32, MACH_RCV_LARGE) == MACH_RCV_TOO_LARGE);
  assert(delivered->head.msgh_size >= sizeof(Packet));
  assert(receive(port, mem, (unsigned)page, 0) == MACH_MSG_SUCCESS);
  assert(delivered->head.msgh_id == 42 && delivered->port.name == carried);
  assert(delivered->payload[599] == 0x62 && !strcmp(delivered->data.address, "receipt"));
  assert(((mach_port_t*)delivered->names.address)[1] == carried);
  check_send_refs(carried, 5);
  mach_msg_destroy(&delivered->head);
  check_send_refs(carried, 1);
  assert(munmap(mem, 2 * page) == 0);
  assert(mach_port_deallocate(mach_task_self(), port) == KERN_SUCCESS);
  assert(mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1) == KERN_SUCCESS);
  assert(mach_port_deallocate(mach_task_self(), carried) == KERN_SUCCESS);
  assert(mach_port_mod_refs(mach_task_self(), carried, MACH_PORT_RIGHT_RECEIVE, -1) == KERN_SUCCESS);
  puts("PASS Mach receive copyout, LARGE retry, out-of-line data and port references");
  return 0;
}

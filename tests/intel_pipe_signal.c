// SPDX-License-Identifier: GPL-3.0-or-later
// Guest Darwin regression test for pipe options used by the media queues.
#include <sys/fcntl.h>
#include <sys/uio.h>
#include <sys/socket.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <signal.h>
#include <string.h>
static volatile sig_atomic_t received;
static void got(int sig) { if(sig==SIGPIPE) ++received; }
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAIL %d %s err=%d signals=%d\n",__LINE__,#x,errno,received);return __LINE__; } } while(0)
int main(void) {
  CHECK(signal(SIGPIPE,got)!=SIG_ERR);
  int v[2],a[2];
  CHECK(pipe(v)==0 && pipe(a)==0);
  CHECK(fcntl(v[1],F_GETNOSIGPIPE)==0);
  int dup1=dup(v[1]);CHECK(dup1>=0);
  CHECK(fcntl(v[1],F_SETFL,O_NONBLOCK)==0);
  CHECK(fcntl(v[1],F_SETNOSIGPIPE,1)==0);
  CHECK(fcntl(v[1],F_GETNOSIGPIPE)==1 && fcntl(dup1,F_GETNOSIGPIPE)==1);
  CHECK(fcntl(v[0],F_GETNOSIGPIPE)==0 && fcntl(a[1],F_GETNOSIGPIPE)==0);
  int dup2fd=fcntl(dup1,F_DUPFD,17);CHECK(dup2fd>=17);
  CHECK(fcntl(dup2fd,F_GETNOSIGPIPE)==1);
  CHECK(fcntl(v[1],F_GETFL)&O_NONBLOCK);
  CHECK(write(v[1],"ok",2)==2); char buf[2];
  CHECK(read(v[0],buf,2)==2 && memcmp(buf,"ok",2)==0);
  CHECK(close(v[0])==0); struct iovec vec={buf,sizeof buf};
  CHECK(write(dup1,"x",1)==-1 && errno==EPIPE);
  CHECK(writev(dup2fd,&vec,1)==-1 && errno==EPIPE);
  CHECK(received==0);
  CHECK(fcntl(dup2fd,F_SETNOSIGPIPE,0)==0);
  CHECK(fcntl(v[1],F_GETNOSIGPIPE)==0);
  CHECK(write(v[1],"a",1)==-1 && errno==EPIPE);
  CHECK(received==1);
  CHECK(fcntl(dup1,F_SETNOSIGPIPE,1)==0);
  CHECK(dup2(a[1],dup1)==dup1 && fcntl(dup1,F_GETNOSIGPIPE)==0);
  CHECK(close(dup2fd)==0);
  CHECK(fcntl(dup2fd,F_SETNOSIGPIPE,1)==-1 && errno==EBADF);
  CHECK(fcntl(dup2fd,F_GETNOSIGPIPE)==-1 && errno==EBADF);
  puts("PASS pipe flags, duplicate before/after, endpoints, nonblocking, write/writev EPIPE, SIGPIPE restore, reuse, EBADF");
  return 0;
}

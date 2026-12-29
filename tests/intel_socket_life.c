// SPDX-License-Identifier: GPL-3.0-or-later
// Isolated guest only. Rename, duplicate, chown, replace, then verify
// an AF_UNIX listener and its pathname keep separate identities.
#include <stdlib.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
static int owner(const char *path,int fd,uid_t uid,gid_t gid,int line) {
    struct stat s;
    if((fd<0 ? lstat(path,&s):fstat(fd,&s)) || !S_ISSOCK(s.st_mode))return 1;
    if(s.st_uid==uid && s.st_gid==gid)return 0;
    printf("line %d wanted %u/%u, got %u/%u\n",line,uid,gid,s.st_uid,s.st_gid);
    return 1;
}
#define CHECK(p,fd,u,g) err+=owner(p,fd,u,g,__LINE__)
int main(void) {
    setbuf(stdout,NULL);alarm(9);
    if(getuid()!=0 || chmod("/private/tmp",01777))return 10;
    const char moved[]="/tmp/check-moved.sock";
    struct sockaddr_un a={.sun_len=sizeof a,.sun_family=AF_UNIX,.sun_path="/tmp/check-owner.sock"};
    int err=0;
    int root=socket(AF_UNIX,SOCK_STREAM,0);
    if(root<0 || bind(root,(void*)&a,sizeof a))return 11;
    CHECK(a.sun_path,-1,0,0);
    if(chown(a.sun_path,501,20))return 12;
    CHECK(a.sun_path,-1,501,20);
    CHECK(NULL,root,0,0);
    if(rename(a.sun_path,moved))return 13;
    CHECK(moved,-1,501,20);
    if(setgid(42)||setuid(502))return 14;
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    if(fd<0 || bind(fd,(void*)&a,sizeof a))return 15;
    CHECK(a.sun_path,-1,502,42);
    CHECK(NULL,fd,502,42);
    int d=dup(fd);if(d<0)return 16;
    close(fd);
    CHECK(NULL,d,502,42);
    CHECK(moved,-1,501,20);
    struct sockaddr_un tmp={.sun_len=sizeof tmp,.sun_family=AF_UNIX,.sun_path="/tmp/churn.sock"};
    for(int i=0;i<6000;++i){
        int y=socket(AF_UNIX,SOCK_STREAM,0);
        if(y<0 || bind(y,(void*)&tmp,sizeof tmp) || unlink(tmp.sun_path))return 25;
        close(y);
    }
    CHECK(moved,-1,501,20);
    CHECK(a.sun_path,-1,502,42);
    CHECK(NULL,d,502,42);
    int pair[2];if(socketpair(AF_UNIX,SOCK_STREAM,0,pair))return 17;
    CHECK(NULL,pair[1],502,42);
    if(unlink(a.sun_path))return 18;
    CHECK(NULL,d,502,42);
    close(d);close(pair[0]);close(pair[1]);close(root);
    printf("SOCKET_LIFE errors=%d\n",err);
    return err?1:0;
}

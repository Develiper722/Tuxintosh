// SPDX-License-Identifier: GPL-3.0-or-later
// Run only inside a disposable Tuxintosh CLI root. The two processes deliberately
// use different unprivileged guest IDs so returning one's own IDs cannot pass.
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/ucred.h>
#include <sys/wait.h>
#include <sys/stat.h>

_Static_assert(sizeof(struct xucred)==76 && offsetof(struct xucred,cr_groups)==12,"unexpected Darwin xucred");
static int invalid(int fd, int expected) {
    struct xucred x;
    memset(&x,0xa5,sizeof x);
    socklen_t n=sizeof x;
    int rc=getsockopt(fd,SOL_LOCAL,LOCAL_PEERCRED,&x,&n);
    return !(rc==-1 && errno==expected && x.cr_uid==0xa5a5a5a5U);
}
static int check(int fd, uid_t uid, gid_t gid) {
    uid_t u=999;gid_t g=999;
    int rc=getpeereid(fd,&u,&g);
    int fails=(rc || u!=uid || g!=gid);
    struct xucred x;
    memset(&x,0xa5,sizeof x);
    socklen_t n=sizeof x;
    if(getsockopt(fd,SOL_LOCAL,LOCAL_PEERCRED,&x,&n)!=0 ||
       n!=sizeof x || x.cr_version!=XUCRED_VERSION || x.cr_uid!=uid ||
       x.cr_ngroups!=1 || x.cr_groups[0]!=gid)++fails;
    for (size_t i=1;i<sizeof x.cr_groups / sizeof x.cr_groups[0];++i)
        if(x.cr_groups[i]){++fails;break;}
    unsigned char small[9];memset(small,0xa5,sizeof small);
    n=8;
    if(getsockopt(fd,SOL_LOCAL,LOCAL_PEERCRED,small,&n)!=0 ||
       n!=8 || memcmp(small,&x,8) || small[8]!=0xa5)++fails;
    printf("peer %u/%u wanted %u/%u errors=%d\n",u,g,uid,gid,fails);
    return fails;
}
int main(void) {
    setbuf(stdout,NULL);
    alarm(8);
    if(getuid()!=0 || chmod("/private/tmp",01777))return 10;
    int start[2];
    if(pipe(start))return 11;
    struct sockaddr_un a={.sun_len=sizeof a,.sun_family=AF_UNIX,.sun_path="/tmp/lab-peer-ids.sock"};
    pid_t child=fork();
    char b;
    if(child<0)return 12;
    if(!child) {
        close(start[1]);
        if(setgid(42) || setuid(502) || read(start[0],&b,1)!=1)_exit(13);
        int fd=socket(AF_UNIX,SOCK_STREAM,0);
        if(fd<0 || connect(fd,(struct sockaddr*)&a,sizeof a))_exit(14);
        int d=dup(fd);
        close(fd);
        if(d<0)_exit(15);
        int err=check(d,501,20);
        if(write(d,"c",1)!=1 || read(d,&b,1)!=1)_exit(16);
        close(d);
        _exit(err);
    }
    close(start[0]);
    if(setgid(20) || setuid(501))return 17;
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    if(fd<0)return 18;
    int err=invalid(fd,ENOTCONN);
    umask(0);
    if(bind(fd,(struct sockaddr*)&a,sizeof a) || listen(fd,2) || write(start[1],"s",1)!=1)return 19;
    int c=accept(fd,NULL,NULL);
    if(c<0 || read(c,&b,1)!=1)return 20;
    err+=check(c,502,42);
    if(write(c,"s",1)!=1)return 21;
    int status;
    if(waitpid(child,&status,0)!=child || !WIFEXITED(status))return 22;
    err+=WEXITSTATUS(status);
    err+=invalid(c,ESRCH);
    close(c);close(fd);unlink(a.sun_path);
    int pair[2];
    if(socketpair(AF_UNIX,SOCK_STREAM,0,pair))return 23;
    err+=check(pair[1],501,20);
    close(pair[0]);close(pair[1]);
    int dgram=socket(AF_UNIX,SOCK_DGRAM,0);
    if(dgram<0)return 24;
    err+=invalid(dgram,ENOPROTOOPT);
    close(dgram);
    printf("PEER_IDS errors=%d\n",err);
    return err?1:0;
}

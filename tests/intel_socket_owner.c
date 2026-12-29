// SPDX-License-Identifier: GPL-3.0-or-later
// Two ordinary processes on a private Mac test root. Verify Darwin process
// identifiers in both directions, including descriptor duplication.
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <sys/stat.h>
static int query(int fd,pid_t wanted,const char *which) {
    pid_t p=-1; socklen_t n=sizeof(p);errno=0;
    int rc=getsockopt(fd,SOL_LOCAL,LOCAL_PEERPID,&p,&n);
    int e=errno;
    printf("%s want=%d got=%d rc=%d errno=%d size=%u\n",which,wanted,p,rc,e,(unsigned)n);
    if(!wanted) return !(rc==-1 && e==ENOTCONN && p==-1);
    return !(rc==0 && n==sizeof(p) && p==wanted && p>0);
}
int main(void){
    setbuf(stdout,NULL);alarm(7);
    if(chmod("/private/tmp",01777) || setgid(20) || setuid(501))return 40;
    uid_t uid=getuid(); gid_t gid=getgid();
    if(uid!=501||gid!=20)return 41;
    if(mkdir("/tmp/diagnostic-lab123456",0700))return 42;
    struct stat sb;
    if(lstat("/tmp/diagnostic-lab123456",&sb))return 43;
    printf("directory uid=%d gid=%d mode=%o\n",sb.st_uid,sb.st_gid,sb.st_mode&0777);
    pid_t parent=getpid();
    struct sockaddr_un a = {.sun_len=sizeof(a),.sun_family=AF_UNIX,.sun_path="/tmp/diagnostic-lab123456/settings.sock"};
    int listener=socket(AF_UNIX,SOCK_STREAM,0);
    if(listener<0)return 20;
    int errors=query(listener,0,"unconnected");
    if(bind(listener,(struct sockaddr*)&a,sizeof(a)) || listen(listener,3)){perror("bind/listen");return 21;}
    if(lstat(a.sun_path,&sb))return 44;
    printf("socket uid=%d gid=%d mode=%o\n",sb.st_uid,sb.st_gid,sb.st_mode&0777);
    if(sb.st_uid!=uid || sb.st_gid!=gid) { puts("wrong socket owner");++errors; }
    int pair[2];
    if(socketpair(AF_UNIX,SOCK_STREAM,0,pair))return 22;
    errors+=query(pair[0],parent,"pair");
    int typ=-1; socklen_t size=sizeof(typ);
    if(getsockopt(pair[1],SOL_SOCKET,SO_TYPE,&typ,&size)!=0 || typ!=SOCK_STREAM)return 23;
    // Darwin copies out the requested prefix up to sizeof(pid_t).
    unsigned char prefix[8];
    memset(prefix,0xa5,sizeof prefix); size=2;
    if(getsockopt(pair[1],SOL_LOCAL,LOCAL_PEERPID,prefix,&size) || size!=2 ||
       memcmp(&parent,prefix,2) || prefix[2]!=0xa5)++errors;
    size=sizeof prefix;
    if(getsockopt(pair[1],SOL_LOCAL,LOCAL_PEERPID,prefix,&size) || size!=sizeof parent ||
       memcmp(&parent,prefix,sizeof parent) || prefix[4]!=0xa5)++errors;
    close(pair[0]);close(pair[1]);
    int dgram=socket(AF_UNIX,SOCK_DGRAM,0);
    pid_t unused=-1;size=sizeof unused;
    if(dgram<0 || getsockopt(dgram,SOL_LOCAL,LOCAL_PEERPID,&unused,&size)!=-1 || unused!=-1)++errors;
    close(dgram);
    printf("option lengths, socket type, unsupported transport errors=%d\n",errors);
    int inet=socket(AF_INET,SOCK_STREAM,0);
    int ttl=53;
    if(inet<0 || setsockopt(inet,IPPROTO_IP,IP_TTL,&ttl,sizeof(ttl)))return 24;
    ttl=-1;size=sizeof(ttl);
    if(getsockopt(inet,IPPROTO_IP,IP_TTL,&ttl,&size)||ttl!=53)return 25;
    close(inet);
    pid_t child=fork();
    if(child<0)return 26;
    if(!child){
        close(listener);
        int client=socket(AF_UNIX,SOCK_STREAM,0);
        if(client<0 || connect(client,(struct sockaddr*)&a,sizeof(a))){perror("connect");_exit(27);}
        int fail=query(client,parent,"client");
        uid_t u=999;gid_t g=999;
        int code=getpeereid(client,&u,&g);
        printf("getpeereid rc=%d uid=%d gid=%d expected=%d/%d\n",code,u,g,uid,gid);
        if(code || u!=uid || g!=gid) { puts("wrong peer owner");++fail; }
        struct sockaddr_un peer={0};socklen_t n=sizeof(peer);
        int pr=getpeername(client,(struct sockaddr*)&peer,&n);
        printf("getpeername rc=%d size=%d correct=%d\n",pr,n,!strcmp(peer.sun_path,"/private/tmp/diagnostic-lab123456/settings.sock"));
        int d=dup(client);
        fail+=query(d,parent,"dup");
        close(d);
        char ack;
        if(write(client,"c",1)!=1||read(client,&ack,1)!=1||ack!='p')_exit(28);
        close(client);_exit(fail);
    }
    int conn=accept(listener,NULL,NULL);
    if(conn<0){perror("accept");return 29;}
    char ack;
    if(read(conn,&ack,1)!=1||ack!='c')return 30;
    errors+=query(conn,child,"server");
    uid_t cu=999;gid_t cg=999;int er=getpeereid(conn,&cu,&cg);
    printf("accepted socket peer rc=%d uid=%d gid=%d expected=%d/%d\n",er,cu,cg,uid,gid);
    if(er || cu!=uid || cg!=gid)++errors;
    if(write(conn,"p",1)!=1)return 31;
    int status;
    if(waitpid(child,&status,0)!=child || !WIFEXITED(status))return 32;
    errors+=WEXITSTATUS(status);
    pid_t gone=-1;size=sizeof gone;errno=0;
    int rc=getsockopt(conn,SOL_LOCAL,LOCAL_PEERPID,&gone,&size);
    printf("after exit rc=%d errno=%d peer=%d\n",rc,errno,gone);
    if(rc!=-1 || gone!=-1)++errors;
    close(conn);close(listener);unlink(a.sun_path);
    printf("OWNER_CHECK errors=%d\n",errors);
    return errors?1:0;
}

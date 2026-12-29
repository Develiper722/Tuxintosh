// Private Darwin CLI fixture. Uses only an isolated synthetic /private/tmp.
#include <stdio.h>
#include <errno.h>
#include <stdint.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>

_Static_assert(sizeof(fstore_t)==32 && F_PREALLOCATE==42,"Intel fstore ABI");
static int failed=0;
#define CHECK(cond) do { if(!(cond)){ printf("FAIL line=%d expr=%s errno=%d\n",__LINE__,#cond,errno); ++failed; }}while(0)
static int reserve(int fd,unsigned flags,int position,off_t off,off_t count,int expected){
    fstore_t r={flags,position,off,count,-17};
    errno=0;int rc=fcntl(fd,F_PREALLOCATE,&r);int e=errno;
    if(!((expected ? (rc==-1 && e==expected && r.fst_bytesalloc==-17) : (rc==0 && r.fst_bytesalloc==count)) &&
        r.fst_flags==flags && r.fst_posmode==position && r.fst_offset==off && r.fst_length==count)){
        printf("FAIL flags=%u pos=%d off=%lld length=%lld got=%d/%d alloc=%lld expected=%d\n",
            flags,position,off,count,rc,e,r.fst_bytesalloc,expected);
        ++failed;
    }
    return rc;
}
int main(int argc,char **argv){
    setbuf(stdout,NULL);
    if(argc!=2 || access("/Library/isolated-alloc",F_OK) || !access("/Users/darwin/Library/Keychains",F_OK))return 77;
    const char *path="/private/tmp/alloc.bin";
    const int length=256*1024;
    struct stat st;
    int fd=open(path,O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0){perror("create");return 1;}
    CHECK(write(fd,"fixture",7)==7 && lseek(fd,3,SEEK_SET)==3);
    CHECK(fstat(fd,&st)==0);
    long long before=st.st_blocks;
    reserve(fd,F_ALLOCATECONTIG,F_PEOFPOSMODE,0,length,ENOTSUP);
    reserve(fd,F_ALLOCATEALL,F_PEOFPOSMODE,0,length,0);
    CHECK(fstat(fd,&st)==0 && st.st_size==7 && st.st_blocks*512>=length && st.st_blocks>before);
    CHECK(lseek(fd,0,SEEK_CUR)==3);
    printf("allocated 512-byte blocks=%lld -> %lld, length=%lld, position=%lld\n",before,st.st_blocks,st.st_size,lseek(fd,0,SEEK_CUR));
    reserve(fd,0,F_PEOFPOSMODE,0,8192,0);
    reserve(fd,F_ALLOCATEALL|F_ALLOCATEPERSIST,F_PEOFPOSMODE,0,16384,0);
    reserve(fd,F_ALLOCATEALL,F_VOLPOSMODE,0,1,ENOTSUP);
    reserve(fd,F_ALLOCATEALL,13,0,1,EINVAL);
    reserve(fd,1,F_PEOFPOSMODE,0,1,EINVAL);
    reserve(fd,F_ALLOCATEALL,F_PEOFPOSMODE,1,1,EINVAL);
    reserve(fd,F_ALLOCATEALL,F_PEOFPOSMODE,0,0,EINVAL);
    reserve(fd,F_ALLOCATEALL,F_PEOFPOSMODE,0,-1,EINVAL);
    reserve(fd,F_ALLOCATEALL,F_PEOFPOSMODE,0,INT64_MAX,EINVAL);
    if(!strcmp(argv[1],"limited"))reserve(fd,F_ALLOCATEALL,F_PEOFPOSMODE,0,8*1024*1024,ENOSPC);
    CHECK(fcntl(fd,F_PREALLOCATE,(fstore_t*)NULL)==-1 && errno==EFAULT);
    CHECK(fstat(fd,&st)==0 && st.st_size==7 && lseek(fd,0,SEEK_CUR)==3);
    char text[16]={0};
    CHECK(pread(fd,text,7,0)==7 && !memcmp(text,"fixture",7));
    CHECK(close(fd)==0);
    fd=open(path,O_RDONLY); CHECK(fd>=0);
    reserve(fd,F_ALLOCATEALL,F_PEOFPOSMODE,0,512,EBADF);
    CHECK(close(fd)==0);
    fd=open(path,O_RDWR); CHECK(fd>=0);
    CHECK(fstat(fd,&st)==0 && st.st_size==7 && lseek(fd,0,SEEK_CUR)==0);
    CHECK(lseek(fd,0,SEEK_END)==7 && write(fd,"-ok",3)==3 && fsync(fd)==0 && close(fd)==0);
    fd=open(path,O_RDONLY);
    CHECK(fd>=0 && read(fd,text,sizeof text)==10 && !memcmp(text,"fixture-ok",10) && close(fd)==0);
    fd=open("/private/tmp/empty.bin",O_CREAT|O_WRONLY|O_EXCL,0600);
    CHECK(fd>=0);reserve(fd,F_ALLOCATEALL,F_PEOFPOSMODE,0,65536,0);
    CHECK(fstat(fd,&st)==0 && !st.st_size && st.st_blocks>=128 && lseek(fd,0,SEEK_CUR)==0);
    CHECK(write(fd,"cache",5)==5 && close(fd)==0);
    int fds[2];CHECK(!pipe(fds));
    reserve(fds[1],F_ALLOCATEALL,F_PEOFPOSMODE,0,1,EINVAL);
    close(fds[0]);close(fds[1]);
    reserve(-1,F_ALLOCATEALL,F_PEOFPOSMODE,0,1,EBADF);
    printf("%s %s F_PREALLOCATE allocation, size and position, fallback, invalid args, overflow, permissions, pipe, reopen/write%s\n",failed?"FAIL":"PASS",argv[1],!strcmp(argv[1],"limited")?", ENOSPC":"");
    return failed!=0;
}

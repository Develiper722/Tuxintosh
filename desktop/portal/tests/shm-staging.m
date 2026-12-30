// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise real scanning and upload preparation with CPU-backed test storage.
// A nil drawable stops submission before any Metal operation is needed.
#import <unistd.h>
#import <errno.h>
#import <assert.h>
#import <stdint.h>
#import <limits.h>
#import <stdio.h>

enum Failure { Normal, Interrupt, Short, EarlyEOF, BadMap, Stale, IOError };
static enum Failure failure;
static unsigned directReads, submitted;
static unsigned char *region;
static char json[PATH_MAX],replacement[PATH_MAX],bgra[PATH_MAX];
static ssize_t probeRead(int fd,void *dst,size_t count) {
    if(region && dst==region+13 && failure==EarlyEOF){failure=Normal;return 0;}
    if(dst!=region)return read(fd,dst,count);
    ++directReads;
    switch(failure){
        case Interrupt:failure=Normal;errno=EINTR;return -1;
        case BadMap:failure=Normal;errno=EFAULT;return -1;
        case IOError:failure=Normal;errno=EIO;return -1;
        case Short:failure=Normal;return read(fd,dst,13);
        case EarlyEOF:return read(fd,dst,13);
        case Stale:failure=Normal;assert(!rename(replacement,json));break;
        case Normal:break;
    }
    return read(fd,dst,count);
}
#define read probeRead
#define main unusedPortalMain
#include "../mac/SurfaceHost.m"
#undef main
#undef read

@interface TestStorage : NSObject
@property(nonatomic,strong) NSMutableData *data;
@end
@implementation TestStorage
- (NSUInteger)length {return _data.length;}
- (void *)contents {return _data.mutableBytes;}
@end

static NSData *expected;
static BOOL borrowed;
@interface TestSurface : Surface
- (void)stage:(TestStorage *)buffer size:(NSSize)size;
@end
@implementation TestSurface
- (void)stage:(TestStorage *)buffer size:(NSSize)size {
    staging=(id)buffer;
    extent=size;
    frames=3;
}
- (void)apply:(NSDictionary *)d parent:(Surface *)owner {
    assert(!owner && [d[@"id"] isEqual:@42]);
}
- (id<MTLCommandBuffer>)submit:(NSData *)pixels size:(NSSize)size dmaSequence:(uint32_t)token {
    assert(!token && !self.pending && [pixels isEqualToData:expected]);
    assert((pixels.bytes==region)==borrowed);
    // Exercise the production contiguous and padded-row staging branches.
    assert(!metal && !gpu && !queue && ![super submit:pixels size:size dmaSequence:token]);
    NSUInteger stride=(4*(NSUInteger)size.width+255)&~(NSUInteger)255;
    for(NSUInteger row=0;row<(NSUInteger)size.height;++row)
        assert(!memcmp(region+row*stride,(const char*)expected.bytes+row*4*(NSUInteger)size.width,4*(NSUInteger)size.width));
    ++submitted;
    return nil;
}
@end

@interface TestHost : Host
- (void)install:(TestSurface *)surface;
@end
@implementation TestHost
- (void)watch {}
- (void)install:(TestSurface *)surface {windows=[@{@42:surface} mutableCopy];}
@end
static void put(const char *path,NSData *data) {
    int fd=open(path,O_CREAT|O_WRONLY|O_TRUNC|O_NOFOLLOW,0600);
    assert(fd>=0 && write(fd,data.bytes,data.length)==(ssize_t)data.length && !close(fd));
}
static void meta(const char *path,unsigned seq,unsigned w){
    NSDictionary *d=@{@"id":@42,@"session":@53,@"transport":@"shm",@"seq":@(seq),@"height":@4,@"width":@(w)};
    put(path,[NSJSONSerialization dataWithJSONObject:d options:0 error:nil]);
}
static NSData *pattern(unsigned seq,unsigned w) {
    NSMutableData *data=[NSMutableData dataWithLength:w*4*4];
    for(NSUInteger i=0;i<data.length;++i)((unsigned char *)data.mutableBytes)[i]=(unsigned char)(seq+i*57+i/23);
    return data;
}
int main(void) {
    @autoreleasepool {
        setvbuf(stdout,NULL,_IONBF,0);
        char folder[]="/tmp/tux-shm-XXXXXX";
        assert(mkdtemp(folder));
        root=[NSString stringWithUTF8String:folder];
        sessionWindows=YES;
        snprintf(json,sizeof json,"%s/win-42.json",folder);
        snprintf(replacement,sizeof replacement,"%s/.pending",folder);
        snprintf(bgra,sizeof bgra,"%s/win-42.bgra",folder);
        NSSize size=NSMakeSize(128,4);
        TestHost *host=[TestHost new];
        TestStorage *buffer=[TestStorage new];
        buffer.data=[NSMutableData dataWithLength:4096];
        region=buffer.data.mutableBytes;
        TestSurface *surface=[[TestSurface alloc]initWithFrame:NSMakeRect(0,0,128,4)];
        surface.key=42;surface.session=53;
        assert(![surface packedStorage:size]);
        [surface stage:buffer size:size];
        [host install:surface];
        meta(json,1,128);expected=pattern(1,128);put(bgra,expected);borrowed=YES;
        [host tick:nil];
        assert(submitted==1 && directReads==1);
        surface.pending=1;
        meta(json,2,128);put(bgra,pattern(2,128));
        [host tick:nil];
        assert(![surface packedStorage:size] && surface.newest==2 && submitted==1 && directReads==1);
        assert(!memcmp(region,expected.bytes,expected.length));
        surface.pending=0;surface.sequence=1;
        puts("PASS aligned read used the same storage and a pending frame blocked writes");
        expected=pattern(2,128);
        failure=IOError;[host tick:nil];
        assert(submitted==1 && !memcmp(region,pattern(1,128).bytes,expected.length));
        failure=EarlyEOF;[host tick:nil];
        assert(submitted==1 && !memcmp(region,expected.bytes,13) && memcmp(region,expected.bytes,expected.length));
        put(bgra,[NSMutableData dataWithLength:expected.length-1]);[host tick:nil];
        put(bgra,[NSMutableData dataWithLength:expected.length+1]);[host tick:nil];
        assert(submitted==1 && directReads==3);
        put(bgra,expected);
        meta(replacement,3,128);
        failure=Stale;[host tick:nil];
        assert(submitted==1 && directReads==4);
        puts("PASS I/O error, partial EOF, wrong lengths and same-size sequence replacement did not submit stale data");
        expected=pattern(3,128);put(bgra,expected);
        failure=Interrupt;[host tick:nil];
        assert(submitted==2 && directReads==6);
        failure=Short;[host tick:nil];
        assert(submitted==3 && directReads==7);
        borrowed=NO;failure=BadMap;[host tick:nil];
        assert(submitted==4 && directReads==8);
        puts("PASS interrupted read, split read, full replacement and mapped-memory fallback");
        meta(json,4,64);expected=pattern(4,64);put(bgra,expected);
        [host tick:nil];assert(submitted==5 && directReads==8);
        meta(json,5,121);expected=pattern(5,121);put(bgra,expected);
        [host tick:nil];[host tick:nil];assert(submitted==7 && directReads==8);
        assert(!rename(bgra,replacement) && !symlink(replacement,bgra));[host tick:nil];
        assert(submitted==7 && !unlink(bgra) && !unlink(replacement) && !unlink(json) && !rmdir(folder));
        puts("PASS first-use, resized and padded row fallbacks, symlink refusal");
        puts("probe passed");
    }
    return 0;
}

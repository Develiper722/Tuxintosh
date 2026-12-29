// SPDX-License-Identifier: GPL-3.0-or-later
// Only render into Apfelkern Speakers. The HAL mixes native and bridged
// playback and applies its output gain. No input device or tap is opened.
#include "Playback.h"
#include <pthread.h>
#include <time.h>
static TXPlayback txPlayer;
static uint64_t txPlaybackMS(void){
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return (uint64_t)ts.tv_sec*1000+ts.tv_nsec/1000000;
}
static OSStatus txRenderSpeaker(AudioDeviceID device,const AudioTimeStamp *now,
        const AudioBufferList *unused,const AudioTimeStamp *inputTime,
        AudioBufferList *out,const AudioTimeStamp *outputTime,void *ctx){
    (void)device;(void)now;(void)unused;(void)inputTime;(void)outputTime;
    TXPlayback *p=ctx;
    if(!out || out->mNumberBuffers!=1 || !out->mBuffers[0].mData ||
       out->mBuffers[0].mNumberChannels!=2 || out->mBuffers[0].mDataByteSize%TXFrameBytes ||
       !out->mBuffers[0].mDataByteSize || out->mBuffers[0].mDataByteSize>4096*TXFrameBytes){
        atomic_store(&p->failed,1);
        return kAudioDeviceUnsupportedFormatError;
    }
    txRenderPCM(p,out->mBuffers[0].mData,out->mBuffers[0].mDataByteSize/TXFrameBytes);
    return noErr;
}
static bool txSpeaker(AudioDeviceID *device){
    AudioObjectPropertyAddress prop={kAudioDevicePropertyModelUID,kAudioObjectPropertyScopeGlobal,0};
    CFStringRef model=NULL;
    if(!txGetControl(kAudioObjectSystemObject,&txDefaultOut,device,sizeof *device) || !*device ||
       !txGetControl(*device,&prop,&model,sizeof model) || !model)return false;
    bool ours=CFEqual(model,CFSTR("ApfelkernAudio"));
    CFRelease(model);
    if(!ours)return false;
    AudioStreamID stream=0;
    prop.mSelector=kAudioDevicePropertyStreams;
    prop.mScope=kAudioObjectPropertyScopeOutput;
    if(!txGetControl(*device,&prop,&stream,sizeof stream) || !stream)return false;
    AudioStreamBasicDescription fmt={0};
    prop.mSelector=kAudioStreamPropertyVirtualFormat;
    prop.mScope=kAudioObjectPropertyScopeGlobal;
    return txGetControl(stream,&prop,&fmt,sizeof fmt) && fmt.mSampleRate==48000 &&
        fmt.mFormatID==kAudioFormatLinearPCM && (fmt.mFormatFlags&kAudioFormatFlagIsFloat) &&
        !(fmt.mFormatFlags&(kAudioFormatFlagIsBigEndian|kAudioFormatFlagIsNonInterleaved)) &&
        fmt.mBitsPerChannel==32 && fmt.mChannelsPerFrame==2 && fmt.mBytesPerFrame==TXFrameBytes;
}
static bool txPlaybackEndpoint(const struct stat *st,const struct stat *pipe){
    // ikernel gives fstatat the guest volume id but fstat of a FIFO can
    // report the host device id. Compare like-for-like device ids only.
    return S_ISFIFO(st->st_mode) && (st->st_mode&0777)==0600 && st->st_nlink==1 &&
        st->st_ino==pipe->st_ino;
}
static bool txPlaybackPipe(int box,const struct stat *pipe){
    struct stat st;
    return !fstatat(box,"active",&st,AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode) &&
        !fstatat(box,"playback",&st,AT_SYMLINK_NOFOLLOW) &&
        st.st_dev==pipe->st_dev && txPlaybackEndpoint(&st,pipe);
}
static bool txPlaybackReady(int box){
    const char *tmp=".playback-stage";
    unlinkat(box,tmp,0);
    int fd=openat(box,tmp,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
    if(fd<0)return false;
    bool ok=write(fd,"v1\n",3)==3;
    if(close(fd) || !ok || renameat(box,tmp,box,"playback-ready")){
        unlinkat(box,tmp,0);
        return false;
    }
    return true;
}
static void txPlayStream(int box,int fd,const struct stat *pipe,
                         AudioDeviceID device,AudioDeviceIOProcID proc){
    struct pollfd wait={.fd=fd,.events=POLLIN};
    bool running=false;
    uint64_t checked=0,lastWrite=0,primed=0,health=0;
    unsigned ticks=atomic_load(&txPlayer.ticks);
    for(;;){
        int rc=poll(&wait,1,primed?3:running?40:300);
        if(rc<0 && errno==EINTR)continue;
        if(rc<0 || (wait.revents&(POLLNVAL|POLLERR|POLLHUP)) || atomic_load(&txPlayer.failed))break;
        uint64_t now=txPlaybackMS();
        if(now-checked>=500){
            AudioDeviceID current=0;
            if(!txPlaybackPipe(box,pipe) ||
               !txGetControl(kAudioObjectSystemObject,&txDefaultOut,&current,sizeof current) ||
               current!=device)break;
            checked=now;
        }
        if(rc){
            ssize_t n=read(fd,txPlayer.bytes+txPlayer.partial,sizeof(txPlayer.bytes)-txPlayer.partial);
            if(n<0 && (errno==EINTR || errno==EAGAIN))continue;
            if(n<=0)break;
            txAcceptPCM(&txPlayer,(unsigned)n);
            lastWrite=now;
            if(!running && !primed && txPendingPCM(&txPlayer))primed=now;
        }
        if(!running && primed && (txPendingPCM(&txPlayer)>=TXBlock || now-primed>=12)){
            if(AudioDeviceStart(device,proc)!=noErr)break;
            running=true;primed=0;health=now;
        }
        if(running){
            unsigned next=atomic_load(&txPlayer.ticks);
            if(next!=ticks){ticks=next;health=now;}
            if(now-health>=600)break;
            if(now-lastWrite>=250 && !txPendingPCM(&txPlayer)){
                if(AudioDeviceStop(device,proc)!=noErr)break;
                running=false;
                txResetPCM(&txPlayer);
            }
        }
    }
    if(txPlaybackPipe(box,pipe))unlinkat(box,"playback-ready",0);
    if(running)AudioDeviceStop(device,proc);
}
static void *txPlaybackThread(void *arg){
    int box=(int)(intptr_t)arg;
    struct stat pipe;
    if(fstatat(box,"playback",&pipe,AT_SYMLINK_NOFOLLOW) || !txPlaybackPipe(box,&pipe))return NULL;
    while(txPlaybackPipe(box,&pipe)){
        unlinkat(box,"playback-ready",0);
        AudioDeviceID device=0;
        AudioDeviceIOProcID proc=NULL;
        txResetPCM(&txPlayer);
        if(txSpeaker(&device) &&
            AudioDeviceCreateIOProcID(device,txRenderSpeaker,&txPlayer,&proc)==noErr){
            // A local write end prevents repeated HUP while no clients play.
            int fd=openat(box,"playback",O_NONBLOCK|O_RDWR|O_CLOEXEC|O_NOFOLLOW);
            struct stat st;
            if(fd>=0 && !fstat(fd,&st) && txPlaybackEndpoint(&st,&pipe) &&
               txPlaybackPipe(box,&pipe) && txPlaybackReady(box))
                txPlayStream(box,fd,&pipe,device,proc);
            if(fd>=0)close(fd);
            if(AudioDeviceDestroyIOProcID(device,proc)!=noErr)return NULL;
        }
        sleep(2);
    }
    return NULL;
}
static void txStartPlayback(int box){
    struct stat st;
    if(fstatat(box,"playback",&st,AT_SYMLINK_NOFOLLOW) || !S_ISFIFO(st.st_mode))return;
    pthread_t thread;
    if(!pthread_create(&thread,NULL,txPlaybackThread,(void *)(intptr_t)box))pthread_detach(thread);
}

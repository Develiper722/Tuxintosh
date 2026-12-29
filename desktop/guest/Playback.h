// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

// One FIFO producer and one speaker callback. Each index belongs to exactly
// one side. The callback never allocates, waits on a lock or touches a file.
_Static_assert(ATOMIC_INT_LOCK_FREE==2, "lock-free playback counters required");
enum { TXCapacity=8192, TXBlock=512, TXFrameBytes=8 };
typedef struct {
    _Atomic unsigned readAt, writeAt, ticks, failed;
    float samples[TXCapacity][2];
    unsigned partial;
    unsigned char bytes[TXBlock*TXFrameBytes];
} TXPlayback;

static inline void txResetPCM(TXPlayback *p) {
    // Called only while the device is stopped.
    atomic_store(&p->readAt,0);
    atomic_store(&p->writeAt,0);
    atomic_store(&p->failed,0);
    p->partial=0;
}
static inline unsigned txPendingPCM(TXPlayback *p){
    unsigned at=atomic_load_explicit(&p->writeAt,memory_order_relaxed);
    return at-atomic_load_explicit(&p->readAt,memory_order_acquire);
}
// The caller reads at most sizeof(bytes)-partial bytes into bytes+partial.
// Preserve an incomplete stereo frame across short reads.
static inline void txAcceptPCM(TXPlayback *p,unsigned count){
    count+=p->partial;
    unsigned n=count/TXFrameBytes;
    unsigned space=TXCapacity-txPendingPCM(p);
    unsigned at=atomic_load_explicit(&p->writeAt,memory_order_relaxed);
    for(unsigned i=0;i<n && i<space;++i){
        float frame[2];
        memcpy(frame,p->bytes+i*TXFrameBytes,TXFrameBytes);
        for(unsigned ch=0;ch<2;++ch){
            float v=frame[ch];
            p->samples[at&(TXCapacity-1)][ch]=!isfinite(v)?0.f:v>1.f?1.f:v< -1.f?-1.f:v;
        }
        ++at;
    }
    atomic_store_explicit(&p->writeAt,at,memory_order_release);
    p->partial=count%TXFrameBytes;
    if(p->partial)memmove(p->bytes,p->bytes+n*TXFrameBytes,p->partial);
}
static inline void txRenderPCM(TXPlayback *p,void *output,unsigned frames) {
    unsigned at=atomic_load_explicit(&p->readAt,memory_order_relaxed);
    unsigned available=atomic_load_explicit(&p->writeAt,memory_order_acquire)-at;
    // A paused guest must not replay old sound on recovery. Keep a small
    // scheduling cushion above the hardware period (10.7 ms by default).
    unsigned limit=frames+TXBlock*2;
    if(available>limit){
        at+=available-limit;
        available=limit;
    }
    unsigned n=frames<available?frames:available;
    unsigned pos=at&(TXCapacity-1);
    unsigned head=n<TXCapacity-pos?n:TXCapacity-pos;
    memcpy(output,p->samples[pos],head*TXFrameBytes);
    unsigned char *out=output;
    if(head<n)memcpy(out+head*TXFrameBytes,p->samples,(n-head)*TXFrameBytes);
    if(n<frames)memset(out+n*TXFrameBytes,0,(frames-n)*TXFrameBytes);
    atomic_store_explicit(&p->readAt,at+n,memory_order_release);
    atomic_fetch_add_explicit(&p->ticks,1,memory_order_relaxed);
}

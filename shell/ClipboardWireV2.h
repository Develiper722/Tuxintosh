// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <sys/time.h>

// Native little-endian local transport. No file contents are in the URL list.
enum { TXText, TXHTML, TXRTF, TXPNG, TXURLs, TXCount };
enum { TXMagic=0x32435854, TXMaxPayload=80*1024*1024 };
typedef struct {
    uint32_t magic,reserved;
    uint64_t micros;
    uint32_t sizes[TXCount],padding;
} TXHeader;
static inline uint64_t txNow(void){
    struct timeval tv;
    gettimeofday(&tv,0);
    return (uint64_t)tv.tv_sec*1000000+tv.tv_usec;
}
static inline uint32_t txLimit(int slot){
    return (uint32_t)(slot==TXPNG ? 64 : slot==TXURLs ? 1 : 8)*1024*1024;
}
static inline int txValid(const TXHeader* h,uint64_t bytes){
    if(h->magic!=TXMagic || h->reserved || h->padding || !h->micros || h->micros>txNow()+2000000)return 0;
    uint64_t n=0;
    for(int i=0;i<TXCount;i++){
        if(h->sizes[i]>txLimit(i))return 0;
        n+=h->sizes[i];
    }
    return n>0 && n<=TXMaxPayload && bytes==sizeof(*h)+n && (!h->sizes[TXURLs] || h->sizes[TXURLs]==n);
}

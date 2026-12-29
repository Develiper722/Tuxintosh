// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>

// One independent reducer per top level. Buffer sequences describe pixels;
// Linux can ask to minimize, restore or change mode without redrawing them.
typedef enum {
    TXNothing, TXEnter, TXLeave, TXMinimize, TXRaise, TXZoom
} TXAction;
typedef struct {
    int revision, minimized, raised;
    bool full, zoom, zoomPending;
    TXAction visibility, busy;
    int startedAt;
    bool fromMac;
    unsigned ticket;
} TXWindowState;

static inline bool txReadMode(TXWindowState *s, int rev, bool full, bool zoom,
                              int minimized, int raised) {
    if(rev < s->revision)return false;
    bool changed=false;
    // Old compositors send no revision. On new ones an in-flight frame must
    // never undo a change the user just made with the Mac window controls.
    if(!rev || rev>s->revision){
        changed=s->full!=full || s->zoom!=zoom;
        if(s->zoom!=zoom)s->zoomPending=true;
        s->full=full;
        s->zoom=zoom;
        s->revision=rev;
    }
    bool minimize=minimized>s->minimized, raise=raised>s->raised;
    if(!minimize && !raise)return changed;
    if(minimize)s->minimized=minimized;
    if(raise)s->raised=raised;
    // The counters are issued from one clock. Two requests can coalesce
    // into a single metadata file. Old compositors had independent clocks.
    if(rev) {
        if((minimize && minimized>=s->raised) || (raise && raised>=s->minimized))
            s->visibility=s->minimized>s->raised ? TXMinimize : TXRaise;
        else return changed;
    }else s->visibility=raise ? TXRaise : TXMinimize;
    return true;
}

// Fullscreen is asynchronous. Keep newer requests pending until AppKit
// finishes the transition. Leave the Space before sending a window to Dock,
// retaining the requested fullscreen state for when the user restores it.
static inline TXAction txNextWindowAction(TXWindowState *s, bool full, bool mini, bool zoom) {
    if(s->busy)return TXNothing;
    if(s->visibility==TXMinimize){
        if(full)return TXLeave;
        s->visibility=TXNothing;
        return mini ? TXNothing : TXMinimize;
    }
    if(s->visibility==TXRaise){
        s->visibility=TXNothing;
        return TXRaise;
    }
    if(mini)return TXNothing;
    if(full!=s->full)return s->full ? TXEnter : TXLeave;
    if(!full && s->zoomPending){
        s->zoomPending=false;
        if(zoom!=s->zoom)return TXZoom;
    }
    return TXNothing;
}
static inline void txBeginWindowAction(TXWindowState *s, TXAction op, bool fromMac) {
    s->startedAt=s->revision;
    s->busy=op;
    s->fromMac=fromMac;
    ++s->ticket;
}
// Return true when the Linux side needs a correction. Acknowledging a
// superseded or successful Linux request can reverse its next request.
static inline bool txEndFull(TXWindowState *s, bool full) {
    if(s->busy!=TXEnter && s->busy!=TXLeave)return false;
    bool failed=full!=(s->busy==TXEnter);
    s->busy=TXNothing;
    if(s->startedAt!=s->revision)return false;
    if(failed && full && s->visibility==TXMinimize)s->visibility=TXNothing;
    if((!s->fromMac && !failed) || s->full==full)return false;
    s->full=full;
    return true;
}

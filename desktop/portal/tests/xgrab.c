// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic XWayland client. Inert unless launched on the test server's own display.
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xfixes.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv){
  assert(argc==2 && argv[1][0]==':' && atoi(argv[1]+1)>=10000 && getenv("DISPLAY") && !strcmp(argv[1],getenv("DISPLAY")));
  setvbuf(stdout,NULL,_IONBF,0);
  Display *d=XOpenDisplay(argv[1]);assert(d);
  Window root=DefaultRootWindow(d);
  Window w=XCreateSimpleWindow(d,root,45,45,360,240,1,0,0x337799);
  int opcode,e,err,major=2,minor=2;
  assert(XQueryExtension(d,"XInputExtension",&opcode,&e,&err));
  assert(XIQueryVersion(d,&major,&minor)==Success);
  XStoreName(d,w,"CaptureTest");
  long buttons=ButtonPressMask|ButtonReleaseMask|PointerMotionMask;
  XSelectInput(d,w,StructureNotifyMask|ExposureMask|EnterWindowMask|LeaveWindowMask|FocusChangeMask|buttons);
  unsigned char mask[XIMaskLen(XI_LASTEVENT)]={0};
  XISetMask(mask,XI_RawMotion);
  XIEventMask em={XIAllMasterDevices,sizeof mask,mask};assert(XISelectEvents(d,root,&em,1)==Success);
  XMapWindow(d,w);XFlush(d);
  for(;;){
    XEvent e;XNextEvent(d,&e);
    if(e.type==MapNotify){puts("mapped");XFillRectangle(d,w,DefaultGC(d,DefaultScreen(d)),10,10,100,100);XFlush(d);}
    if(e.type==FocusIn || e.type==FocusOut)printf("focus %d\n",e.type==FocusIn);
    if(e.type==EnterNotify)puts("enter");
    if(e.type==LeaveNotify)puts("leave");
    if(e.type==MotionNotify)printf("motion %d %d\n",e.xmotion.x,e.xmotion.y);
    if(e.type==ButtonPress || e.type==ButtonRelease){
      printf("button %u %d\n",e.xbutton.button,e.type==ButtonPress);
      if(e.xbutton.button==1 && e.type==ButtonPress){
        int ret=XGrabPointer(d,w,True,buttons,GrabModeAsync,GrabModeAsync,w,None,CurrentTime);
        assert(ret==GrabSuccess);XFixesHideCursor(d,w);XWarpPointer(d,None,w,0,0,0,0,180,120);XSync(d,False);puts("grabbed");
      }
      if(e.xbutton.button==1 && e.type==ButtonRelease){
        XFixesShowCursor(d,w);XUngrabPointer(d,CurrentTime);XSync(d,False);puts("ungrabbed");
      }
    }
    if(e.type==GenericEvent && e.xcookie.extension==opcode && XGetEventData(d,&e.xcookie)){
       XIRawEvent *event=e.xcookie.data;
       if(event->evtype==XI_RawMotion) {
          double *vals=event->raw_values;
          printf("raw %d %d",event->deviceid,event->sourceid);
          for(int i=0;i<event->valuators.mask_len*8;++i)if(XIMaskIsSet(event->valuators.mask,i))printf(" %d=%.3f",i,*vals++);
          puts("");
       }
       XFreeEventData(d,&e.xcookie);
    }
  }
}

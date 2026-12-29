// SPDX-License-Identifier: GPL-3.0-or-later
// This fixture is attached only to the private test display. It has no access
// to the real desktop or the host or guest system clipboard.
static struct wl_data_device* clipboard;
static struct wl_data_offer* offer,*test_offer;
static const char* test_type(void){return getenv("TUX_TEST_CLIP_MIME");}
static void source_target(void *unused,struct wl_data_source* src,const char* mime){
    (void)unused;(void)src;(void)mime;
}
static void source_send(void *unused,struct wl_data_source* src,const char* mime,int fd){
    (void)unused;(void)src;
    if(test_type()){
        assert(!strcmp(mime,test_type()));
        FILE *payload=fopen("synthetic-copy","rb");assert(payload);
        unsigned char block[16384];size_t n;
        while((n=fread(block,1,sizeof block,payload))!=0){
            size_t at=0;
            while(at<n){ssize_t out=write(fd,block+at,n-at);assert(out>0);at+=(size_t)out;}
        }
        assert(feof(payload));fclose(payload);close(fd);return;
    }
    assert(!strcmp(mime,"text/plain;charset=utf-8"));
    const char msg[]="fixture-copy";
    assert(write(fd,msg,sizeof(msg)-1)==sizeof(msg)-1);
    puts("sent-clipboard");close(fd);
}
static void source_cancel(void* unused,struct wl_data_source* src){(void)unused;wl_data_source_destroy(src);}
static const struct wl_data_source_listener src_events={source_target,source_send,source_cancel};
static void device_offer(void* unused,struct wl_data_device* device,struct wl_data_offer* incoming){
    (void)unused;(void)device;(void)incoming;
}
static void select_offer(void* unused,struct wl_data_device* device,struct wl_data_offer* incoming){
    (void)unused;(void)device;
    offer=incoming;
}
static const struct wl_data_device_listener device_events={.data_offer=device_offer,.selection=select_offer};
static void activation_granted(void* ptr,struct xdg_activation_token_v1* token,const char* value){
    (void)ptr;
    // Repeating the same token must not raise the second window twice.
    xdg_activation_v1_activate(activation,value,windows[1].surface);
    xdg_activation_v1_activate(activation,value,windows[1].surface);
    xdg_activation_token_v1_destroy(token);
}
static const struct xdg_activation_token_v1_listener activation_events={activation_granted};
static void on_key(void* ptr,struct wl_keyboard* k,uint32_t serial,uint32_t time,uint32_t key,uint32_t state){
    (void)ptr;(void)k;(void)time;
    if(state==WL_KEYBOARD_KEY_STATE_RELEASED)return;
    if(key==46 || (test_type() && key==45)){
        struct xdg_activation_token_v1* token=xdg_activation_v1_get_activation_token(activation);
        xdg_activation_token_v1_add_listener(token,&activation_events,NULL);
        xdg_activation_token_v1_set_serial(token,serial,seat);
        xdg_activation_token_v1_set_surface(token,windows[0].surface);
        xdg_activation_token_v1_commit(token);
        struct wl_data_source* src=wl_data_device_manager_create_data_source(device_manager);
        wl_data_source_add_listener(src,&src_events,NULL);
        wl_data_source_offer(src,"text/plain;charset=utf-8");
        if(test_type())wl_data_source_offer(src,test_type());
        wl_data_device_set_selection(clipboard,src,serial);
    }
    if(test_type() && (key==47 || key==30)){
        const int stale=key==30;
        if(!stale)test_offer=offer;
        assert(test_offer);
        int fds[2];assert(pipe(fds)==0);
        wl_data_offer_receive(test_offer,test_type(),fds[1]);
        close(fds[1]);wl_display_flush(display);
        FILE *expected=stale?NULL:fopen("synthetic-paste","rb");
        unsigned char got[12011],want[12011];
        ssize_t n;
        while((n=read(fds[0],got,sizeof got))>0){
            assert(!stale && expected && fread(want,1,n,expected)==(size_t)n && !memcmp(got,want,n));
        }
        close(fds[0]);assert(n==0);
        if(expected){assert(fgetc(expected)==EOF);fclose(expected);}
        xdg_toplevel_set_title(windows[stale].top,stale?"Revoked":"Received");
        return;
    }
    if(key==47){
        assert(offer);
        int fds[2];assert(pipe(fds)==0);
        wl_data_offer_receive(offer,"text/plain",fds[1]);
        close(fds[1]);wl_display_flush(display);
        char data[4096]={0};ssize_t n=read(fds[0],data,sizeof data);
        close(fds[0]);assert(n==13 && !memcmp(data,"fixture-paste",13));
        puts("received-clipboard");
        xdg_toplevel_set_title(windows->top,"Pasted");
    }
}
static void keymap(void* p,struct wl_keyboard* k,uint32_t fmt,int fd,uint32_t len){
    (void)p;(void)k;(void)fmt;(void)len;close(fd);
}
static void enter(void* p,struct wl_keyboard* k,uint32_t s,struct wl_surface* w,struct wl_array* keys){
    (void)p;(void)k;(void)s;(void)keys;
    if(confinement_test)printf("focus %d\n",w==windows[1].surface?2:1);
}
static void leave(void* p,struct wl_keyboard* k,uint32_t s,struct wl_surface* w){
    (void)p;(void)k;(void)s;(void)w;
}
static void modifiers(void* p,struct wl_keyboard* k,uint32_t s,uint32_t a,uint32_t b,uint32_t c,uint32_t d){
    (void)p;(void)k;(void)s;(void)a;(void)b;(void)c;(void)d;
}
static const struct wl_keyboard_listener keyboard_events={keymap,enter,leave,on_key,modifiers};

// SPDX-License-Identifier: GPL-3.0-or-later
// A remapped writer must stay attached while earlier memory entries are recycled.
#include <mach/mach.h>
#include <mach/vm_map.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#define CHECK(expr) do { if(!(expr)) {printf("check failed line %d at iteration %d\n",__LINE__, i); return 1;}} while(0)
int main(void) {
    int i=0;
    alarm(27);
    const vm_size_t len=getpagesize();
    vm_address_t a=0,b=0,c=0;
    vm_prot_t cur,max;
    mach_port_t t=mach_task_self(),e=0;
    CHECK(vm_allocate(t,&a,len,VM_FLAGS_ANYWHERE)==0);
    CHECK(vm_remap(t,&b,len,0,VM_FLAGS_ANYWHERE,t,a,FALSE,&cur,&max,VM_INHERIT_DEFAULT)==0);
    // Keep a pair of aliases alive without ports or exported handles.
    for (i=1;i<=5000;++i){
        vm_address_t x=0,y=0;
        CHECK(vm_allocate(t,&x,len,VM_FLAGS_ANYWHERE)==0);
        CHECK(vm_remap(t,&y,len,0,VM_FLAGS_ANYWHERE,t,x,FALSE,&cur,&max,VM_INHERIT_DEFAULT)==0);
        *(volatile int*)y=i;
        CHECK(*(volatile int*)x==i);
        CHECK(vm_deallocate(t,y,len)==0);
        CHECK(vm_deallocate(t,x,len)==0);
        *(volatile int*)b=i;
        CHECK(*(volatile int*)a==i);
    }
    memory_object_size_t size=len;
    CHECK(mach_make_memory_entry_64(t,&size,b,0x400041,&e,MACH_PORT_NULL)==0);
    CHECK(vm_map(t,&c,len,0,VM_FLAGS_ANYWHERE,e,0,FALSE,VM_PROT_READ,VM_PROT_READ,VM_INHERIT_DEFAULT)==0);
    CHECK(mach_port_deallocate(t,e)==0);
    *(volatile int*)a=6000;
    CHECK(*(volatile int*)c==6000);
    CHECK(vm_deallocate(t,b,len)==0 && vm_deallocate(t,a,len)==0);
    CHECK(*(volatile int*)c==6000);
    CHECK(vm_deallocate(t,c,len)==0);
    puts("ALIAS_PRESSURE errors=0 recycled=5000");
    return 0;
}

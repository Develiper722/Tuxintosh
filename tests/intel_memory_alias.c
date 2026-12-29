// SPDX-License-Identifier: GPL-3.0-or-later
// Exporting a named memory entry must preserve an existing no-copy remap.
// vm_copy must instead provide an independent point-in-time copy.
#include <mach/mach.h>
#include <mach/vm_map.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>

static void put(vm_address_t base, vm_size_t length, uint32_t tag) {
    volatile uint32_t *words=(volatile uint32_t *)base;
    for(vm_size_t i=0;i<length/sizeof(*words);++i) words[i]=tag^(uint32_t)i;
}
static int check(const char *what, vm_address_t base, vm_size_t length, uint32_t tag) {
    volatile const uint32_t *words=(volatile const uint32_t *)base;
    unsigned errors=0;
    for(vm_size_t i=0;i<length/sizeof(*words);++i)
        if(words[i]!=(tag^(uint32_t)i)) ++errors;
    if(errors) printf("  FAIL %s wrong_words=%u\n",what,errors);
    return errors!=0;
}
#define TRY(expr) do { kern_return_t kr=(expr); if(kr!=KERN_SUCCESS){ \
    printf("  FAIL %s kr=%d\n",#expr,kr); ++errors; goto done; } }while(0)

static int run(vm_prot_t perm, unsigned pages, unsigned padding) {
    mach_port_t task=mach_task_self(),entry=MACH_PORT_NULL;
    vm_address_t a=0,b=0,c=0,s=0;
    vm_size_t page=(vm_size_t)getpagesize(),span=pages*page,off=padding*page,total=span+2*off;
    memory_object_size_t exported=span;
    vm_prot_t cur=0,max=0,prot=perm&(VM_PROT_READ|VM_PROT_WRITE);
    int errors=0;
    printf("perm=0x%x pages=%u padding=%u\n",perm,pages,padding);
    TRY(vm_allocate(task,&a,total,VM_FLAGS_ANYWHERE));
    put(a,off,0xaa000000);
    put(a+off,span,0x11000000);
    put(a+off+span,off,0xbb000000);
    TRY(vm_remap(task,&b,total,0,VM_FLAGS_ANYWHERE,task,a,FALSE,&cur,&max,VM_INHERIT_DEFAULT));
    if((cur&VM_PROT_DEFAULT)!=VM_PROT_DEFAULT || a==b){
        printf("  FAIL remap prot=%x same=%d\n",cur,a==b); ++errors; goto done;
    }
    errors+=check("before export A->B",b+off,span,0x11000000);
    put(b+off,span,0x22000000);
    errors+=check("before export B->A",a+off,span,0x22000000);
    TRY(mach_make_memory_entry_64(task,&exported,a+off,perm,&entry,MACH_PORT_NULL));
    if(exported!=span || !MACH_PORT_VALID(entry)){
        printf("  FAIL export size=%llu valid=%d\n",(unsigned long long)exported,MACH_PORT_VALID(entry)); ++errors; goto done;
    }
    TRY(vm_map(task,&c,span,0,VM_FLAGS_ANYWHERE,entry,0,FALSE,prot,prot,VM_INHERIT_DEFAULT));
    errors+=check("export->C",c,span,0x22000000);
    put(b+off,span,0x33000000);
    errors+=check("B->A",a+off,span,0x33000000);
    errors+=check("B->C",c,span,0x33000000);
    put(a+off,span,0x44000000);
    errors+=check("A->B",b+off,span,0x44000000);
    errors+=check("A->C",c,span,0x44000000);
    if(prot&VM_PROT_WRITE){
        put(c,span,0x55000000);
        errors+=check("C->A",a+off,span,0x55000000);
        errors+=check("C->B",b+off,span,0x55000000);
    }
    put(a+off,span,0x66000000);
    TRY(vm_allocate(task,&s,span,VM_FLAGS_ANYWHERE));
    TRY(vm_copy(task,a+off,span,s));
    errors+=check("snapshot initial",s,span,0x66000000);
    put(a+off,span,0x77000000);
    errors+=check("snapshot after A write",s,span,0x66000000);
    errors+=check("after copy A->B",b+off,span,0x77000000);
    errors+=check("after copy A->C",c,span,0x77000000);
    put(b+off,span,0x88000000);
    errors+=check("snapshot after B write",s,span,0x66000000);
    errors+=check("after copy B->A",a+off,span,0x88000000);
    errors+=check("after copy B->C",c,span,0x88000000);
    // Reestablish identical contents even on a broken alias implementation.
    // An unrelated alias failure must not look like a snapshot failure.
    put(a+off,span,0x88000000);
    put(s,span,0x99000000);
    errors+=check("snapshot isolated from B",b+off,span,0x88000000);
    errors+=check("snapshot isolated from A",a+off,span,0x88000000);
    errors+=check("snapshot isolated from C",c,span,0x88000000);
    errors+=check("left guard A",a,off,0xaa000000);
    errors+=check("left guard B",b,off,0xaa000000);
    errors+=check("right guard A",a+off+span,off,0xbb000000);
    errors+=check("right guard B",b+off+span,off,0xbb000000);
done:
    if(s) vm_deallocate(task,s,span);
    if(c) vm_deallocate(task,c,span);
    if(MACH_PORT_VALID(entry)) mach_port_deallocate(task,entry);
    if(b && b!=a) vm_deallocate(task,b,total);
    if(a) vm_deallocate(task,a,total);
    printf("  errors=%d\n",errors);
    return errors;
}

int main(void) {
    setbuf(stdout,NULL);alarm(8);
    int errors=0;
    for(vm_prot_t perm=0x400041;perm<=0x400043;perm+=2){
        errors+=run(perm,1,0);
        errors+=run(perm,16,0);
        errors+=run(perm,16,2);
    }
    printf("ALIAS_CHECK errors=%d\n",errors);
    return errors!=0;
}

#define LIBCO_C
#include "libco.h"
#include "settings.h"

#include <assert.h>
#include <stdlib.h>
#ifdef LIBCO_MPROTECT
  #include <unistd.h>
  #include <sys/mman.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__vita__)
/* OpenGOAL: words of a context past its registers (r4-r11, sp, lr, d8-d15: 26) with the stack
   bounds it runs with, and where SceLibKernel keeps the running thread's in its TLS (words below
   TPIDRURO, found on a Vita Slim with vita/costack) */
  #define CO_VITA_STACK_LOW 26
  #define CO_VITA_STACK_HIGH 27
  #define CO_VITA_TLS_LOW (-509)
  #define CO_VITA_TLS_HIGH (-510)
#endif
static thread_local unsigned long co_active_buffer[64];
static thread_local cothread_t co_active_handle = 0;
static void (*co_swap)(cothread_t, cothread_t) = 0;

#ifdef LIBCO_MPROTECT
  alignas(4096)
#else
  section(text)
#endif
static const unsigned long co_swap_function[1024] = {
#if defined(__vita__)
  /* OpenGOAL: also save d8-d15, which AAPCS-VFP makes callee-saved too (gcc keeps 64-bit values
     there), so a coroutine's switch doesn't clobber its caller's */
  0xe8a16ff0,  /* stmia r1!, {r4-r11,sp,lr} */
  0xec818b10,  /* vstmia r1, {d8-d15}       */
  0xe8b06ff0,  /* ldmia r0!, {r4-r11,sp,lr} */
  0xec908b10,  /* vldmia r0, {d8-d15}       */
  0xe12fff1e,  /* bx lr                     */
#else
  0xe8a16ff0,  /* stmia r1!, {r4-r11,sp,lr} */
  0xe8b0aff0,  /* ldmia r0!, {r4-r11,sp,pc} */
  0xe12fff1e,  /* bx lr                     */
#endif
};

static void co_init() {
  #ifdef LIBCO_MPROTECT
  unsigned long addr = (unsigned long)co_swap_function;
  unsigned long base = addr - (addr % sysconf(_SC_PAGESIZE));
  unsigned long size = (addr - base) + sizeof co_swap_function;
  mprotect((void*)base, size, PROT_READ | PROT_EXEC);
  #endif
}

cothread_t co_active() {
  if(!co_active_handle) co_active_handle = &co_active_buffer;
  return co_active_handle;
}

cothread_t co_derive(void* memory, unsigned int size, void (*entrypoint)(void)) {
  unsigned long* handle;
  if(!co_swap) {
    co_init();
    co_swap = (void (*)(cothread_t, cothread_t))co_swap_function;
  }
  if(!co_active_handle) co_active_handle = &co_active_buffer;

  if(handle = (unsigned long*)memory) {
    unsigned int offset = (size & ~15);
    unsigned long* p = (unsigned long*)((unsigned char*)handle + offset);
    handle[8] = (unsigned long)p;
    handle[9] = (unsigned long)entrypoint;
#if defined(__vita__)
    handle[CO_VITA_STACK_LOW] = (unsigned long)memory;
    handle[CO_VITA_STACK_HIGH] = (unsigned long)p;
#endif
  }

  return handle;
}

cothread_t co_create(unsigned int size, void (*entrypoint)(void)) {
  void* memory = malloc(size);
  if(!memory) return (cothread_t)0;
  return co_derive(memory, size, entrypoint);
}

void co_delete(cothread_t handle) {
  free(handle);
}

void co_switch(cothread_t handle) {
  cothread_t co_previous_handle = co_active_handle;
#if defined(__vita__)
  /* OpenGOAL: the Vita kernel kills the app (stop reason 0x10006) when it's entered (a system
     call, or a page fault) with sp outside the thread's stack bounds, which SceLibKernel keeps in
     the thread's TLS: a coroutine's stack is outside them. Each context keeps its own stack's
     bounds (a thread's own context takes them from the TLS on its first switch out), and the TLS
     gets the range over both stacks, so sp is inside it before, during and after the switch. */
  {
    unsigned long* tls;
    __asm__ volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(tls));
    unsigned long* prev = (unsigned long*)co_previous_handle;
    unsigned long* next = (unsigned long*)handle;
    if(!prev[CO_VITA_STACK_HIGH]) {
      prev[CO_VITA_STACK_LOW] = tls[CO_VITA_TLS_LOW];
      prev[CO_VITA_STACK_HIGH] = tls[CO_VITA_TLS_HIGH];
    }
    if(next[CO_VITA_STACK_HIGH]) {
      unsigned long lo = prev[CO_VITA_STACK_LOW], hi = prev[CO_VITA_STACK_HIGH];
      if(next[CO_VITA_STACK_LOW] < lo) lo = next[CO_VITA_STACK_LOW];
      if(next[CO_VITA_STACK_HIGH] > hi) hi = next[CO_VITA_STACK_HIGH];
      tls[CO_VITA_TLS_LOW] = lo;
      tls[CO_VITA_TLS_HIGH] = hi;
    }
  }
#endif
  co_swap(co_active_handle = handle, co_previous_handle);
}

int co_serializable() {
  return 1;
}

#ifdef __cplusplus
}
#endif

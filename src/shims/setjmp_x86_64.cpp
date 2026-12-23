// Axiom - Bionic setjmp/longjmp shims (Phase 2).
//
// A wrapper cannot call the host setjmp(): it would save the wrapper's frame.
// The guest jmp_buf is opaque to guest code (only our two shims touch it), so
// we save the callee-saved registers, stack pointer and return address in the
// first 64 bytes of the Bionic jmp_buf (88 bytes on x86_64).  That is enough
// for a non-signal setjmp, which is the only variant Roblox imports.
#include "internal.h"

#include <stdlib.h>

namespace axiom {
namespace shim {

namespace {

#if defined(__x86_64__)
// Layout inside the guest buffer (our own, not Bionic's):
//   0 rbx, 8 rbp, 16 r12, 24 r13, 32 r14, 40 r15, 48 rsp, 56 rip
extern "C" __attribute__((naked)) int axiom_setjmp(void *)
{
    __asm__ __volatile__(
        "movq %rbx, 0(%rdi)\n\t"
        "movq %rbp, 8(%rdi)\n\t"
        "movq %r12, 16(%rdi)\n\t"
        "movq %r13, 24(%rdi)\n\t"
        "movq %r14, 32(%rdi)\n\t"
        "movq %r15, 40(%rdi)\n\t"
        "leaq 8(%rsp), %rdx\n\t"
        "movq %rdx, 48(%rdi)\n\t"
        "movq (%rsp), %rdx\n\t"
        "movq %rdx, 56(%rdi)\n\t"
        "xorl %eax, %eax\n\t"
        "ret\n\t");
}

extern "C" __attribute__((naked, noreturn)) void axiom_longjmp(void *, int)
{
    __asm__ __volatile__(
        "movl %esi, %eax\n\t"
        "testl %eax, %eax\n\t"
        "jne 1f\n\t"
        "movl $1, %eax\n\t"
        "1:\n\t"
        "movq 0(%rdi), %rbx\n\t"
        "movq 8(%rdi), %rbp\n\t"
        "movq 16(%rdi), %r12\n\t"
        "movq 24(%rdi), %r13\n\t"
        "movq 32(%rdi), %r14\n\t"
        "movq 40(%rdi), %r15\n\t"
        "movq 48(%rdi), %rsp\n\t"
        "jmp *56(%rdi)\n\t");
}
#else
// Host-side tests do not exercise setjmp; keep the symbols linkable.
extern "C" int axiom_setjmp(void *)
{
    detail::logf("setjmp shim is x86_64-only");
    abort();
}
extern "C" void axiom_longjmp(void *, int)
{
    detail::logf("longjmp shim is x86_64-only");
    abort();
}
#endif

const Symbol kSetjmpSymbols[] = {
    AXIOM_SHIM("setjmp", axiom_setjmp),
    AXIOM_SHIM("longjmp", axiom_longjmp),
};

}  // namespace

const Symbol *setjmp_symbols() { return kSetjmpSymbols; }
size_t setjmp_symbol_count()
{
    return sizeof(kSetjmpSymbols) / sizeof(kSetjmpSymbols[0]);
}

}  // namespace shim
}  // namespace axiom

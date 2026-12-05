/* SPDX-License-Identifier: Apache-2.0 */
#ifndef KJMP_H
#define KJMP_H
/* setjmp/longjmp and a stack switch for the kernel, x86-64 only. Include from exactly one .c file.
 * kenter(entry, top) calls a Microsoft-ABI function on the stack that ends at `top`; a klongjmp
 * out of it returns to the matching ksetjmp on the original stack. */
#include <stdint.h>
typedef uint64_t kjmp_buf[8];
int ksetjmp(kjmp_buf b) __attribute__((returns_twice));
void klongjmp(kjmp_buf b, int v) __attribute__((noreturn));
void kenter(uint64_t entry, void *stack_top);
__asm__(".text\n.globl ksetjmp\nksetjmp:\n"
	"mov %rbx,0(%rdi)\nmov %rbp,8(%rdi)\nmov %r12,16(%rdi)\nmov %r13,24(%rdi)\n"
	"mov %r14,32(%rdi)\nmov %r15,40(%rdi)\nlea 8(%rsp),%rdx\nmov %rdx,48(%rdi)\n"
	"mov (%rsp),%rdx\nmov %rdx,56(%rdi)\nxor %eax,%eax\nret\n"
	".globl klongjmp\nklongjmp:\nmov %esi,%eax\ntest %eax,%eax\njnz 1f\nmov $1,%eax\n1:\n"
	"mov 0(%rdi),%rbx\nmov 8(%rdi),%rbp\nmov 16(%rdi),%r12\nmov 24(%rdi),%r13\n"
	"mov 32(%rdi),%r14\nmov 40(%rdi),%r15\nmov 48(%rdi),%rsp\njmp *56(%rdi)\n"
	/* kenter(entry, stack_top): call a Microsoft-ABI entry point on another stack */
	".globl kenter\nkenter:\npush %rbp\nmov %rsp,%rbp\nmov %rsi,%rsp\nand $-16,%rsp\n"
	"sub $32,%rsp\ncall *%rdi\nmov %rbp,%rsp\npop %rbp\nret\n");
#endif

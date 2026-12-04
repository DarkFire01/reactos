/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kernel stack sizes for unoptimized builds, shared by C and assembly
 */

#ifndef _NTOSKRNL_STACKSIZE_H
#define _NTOSKRNL_STACKSIZE_H

/* Unoptimized code needs about twice the stack the Windows sizes allow for */
#if defined(__UNOPTIMIZED__) || (defined(__GNUC__) && !defined(__OPTIMIZE__))
#undef KERNEL_STACK_SIZE
#undef KERNEL_LARGE_STACK_SIZE
#undef KERNEL_LARGE_STACK_COMMIT
#if defined(_M_AMD64)
#define KERNEL_STACK_SIZE           (12 * 4096)
#define KERNEL_LARGE_STACK_SIZE     (36 * 4096)
#elif defined(_M_ARM64)
#define KERNEL_STACK_SIZE           (16 * 4096)
#define KERNEL_LARGE_STACK_SIZE     (36 * 4096)
#else
#define KERNEL_STACK_SIZE           (6 * 4096)
#define KERNEL_LARGE_STACK_SIZE     (30 * 4096)
#endif
#define KERNEL_LARGE_STACK_COMMIT   KERNEL_STACK_SIZE
#endif

#endif /* _NTOSKRNL_STACKSIZE_H */

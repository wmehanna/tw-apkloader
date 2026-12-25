.text
.align 4

/*
 * Darwin ARM64 Variadic -> Android AAPCS64 Trampolines
 *
 * On Darwin ARM64, all variadic arguments (GP and FP) are placed on the stack
 * in 8-byte slots starting at [sp, #0], [sp, #8], ...
 * By copying the entry SP into the first free argument register x<K> without
 * modifying SP or LR (x30), the C handler constructs an AAPCS64 va_list with
 * __stack = darwin_sp, __gr_offs = 0, __vr_offs = 0 in O(1).
 */
.macro DARWIN_VARIADIC_TRAMPOLINE name, target_c, k_reg
    .global \name
    .type \name, %function
\name:
    mov \k_reg, sp
    b \target_c
    .size \name, . - \name
.endm

/* Functions with variable arguments */
DARWIN_VARIADIC_TRAMPOLINE darwin_sscanf,        darwin_sscanf_impl,        x2
DARWIN_VARIADIC_TRAMPOLINE darwin_fcntl,         darwin_fcntl_impl,         x2

/* ObjC variadic selectors: x0=self, x1=_cmd, x2=format, [sp]=varargs */
DARWIN_VARIADIC_TRAMPOLINE darwin_objc_stringWithFormat, darwin_objc_stringWithFormat_impl, x3
DARWIN_VARIADIC_TRAMPOLINE darwin_objc_appendFormat,     darwin_objc_appendFormat_impl,     x3
DARWIN_VARIADIC_TRAMPOLINE darwin_objc_arrayWithObjects, darwin_objc_arrayWithObjects_impl, x3
DARWIN_VARIADIC_TRAMPOLINE darwin_objc_dictWithObjectsAndKeys, darwin_objc_dictWithObjectsAndKeys_impl, x3
DARWIN_VARIADIC_TRAMPOLINE darwin_objc_stringByAppendingFormat, darwin_objc_stringByAppendingFormat_impl, x3

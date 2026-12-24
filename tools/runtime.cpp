// Helper functions Visual C++ 14.0 may call that the 2004 exe does not contain (or not under these names).
// tools/build.py compiles this file and links it after the mods.
typedef unsigned int size_t;
#pragma function(memcpy, memset, memcmp, strlen, strcmp, strcpy, strcat)
extern "C" {
void *__cdecl memcpy(void *d, const void *s, size_t n) {
    volatile char *a = (volatile char *)d; const char *b = (const char *)s;
    while (n--) *a++ = *b++;
    return d;
}
void *__cdecl memmove(void *d, const void *s, size_t n) {
    volatile char *a = (volatile char *)d; const char *b = (const char *)s;
    if (a <= b) while (n--) *a++ = *b++;
    else while (n--) a[n] = b[n];
    return d;
}
void *__cdecl memset(void *d, int c, size_t n) {
    volatile char *a = (volatile char *)d;
    while (n--) *a++ = (char)c;
    return d;
}
int __cdecl memcmp(const void *x, const void *y, size_t n) {
    const unsigned char *a = (const unsigned char *)x, *b = (const unsigned char *)y;
    for (; n; --n, ++a, ++b) if (*a != *b) return *a < *b ? -1 : 1;
    return 0;
}
size_t __cdecl strlen(const char *s) { const volatile char *p = s; while (*p) ++p; return (size_t)(p - s); }
int __cdecl strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *(unsigned char *)a < *(unsigned char *)b ? -1 : *(unsigned char *)a > *(unsigned char *)b;
}
char *__cdecl strcpy(char *d, const char *s) { volatile char *p = d; while ((*p++ = *s++) != 0) {} return d; }
char *__cdecl strcat(char *d, const char *s) { volatile char *p = d; while (*p) ++p; while ((*p++ = *s++) != 0) {} return d; }

__declspec(naked) void __cdecl _ftol2() {   // ST0 -> EDX:EAX, truncated
    __asm {
        sub esp, 12
        fnstcw word ptr [esp]
        movzx eax, word ptr [esp]
        or eax, 0C00h
        mov word ptr [esp + 2], ax
        fldcw word ptr [esp + 2]
        fistp qword ptr [esp + 4]
        fldcw word ptr [esp]
        mov eax, dword ptr [esp + 4]
        mov edx, dword ptr [esp + 8]
        add esp, 12
        ret
    }
}
__declspec(naked) void __cdecl _ftol2_sse() { __asm jmp _ftol2 }
__declspec(naked) void __cdecl _allmul() {
    __asm {
        mov eax, dword ptr [esp + 4]
        mul dword ptr [esp + 12]
        mov ecx, eax
        push edx
        mov eax, dword ptr [esp + 8]
        imul eax, dword ptr [esp + 20]
        add dword ptr [esp], eax
        mov eax, dword ptr [esp + 12]
        imul eax, dword ptr [esp + 16]
        add dword ptr [esp], eax
        mov eax, ecx
        pop edx
        ret 16
    }
}
}

// The 2004 compiler wrote these as single instructions; this one calls them unless told to ignore exact rounding.
extern "C" __declspec(naked) void __cdecl _CIsqrt() { __asm fsqrt __asm ret }
extern "C" __declspec(naked) void __cdecl _CIsin() { __asm fsin __asm ret }
extern "C" __declspec(naked) void __cdecl _CIcos() { __asm fcos __asm ret }
extern "C" __declspec(naked) void __cdecl _CItan() { __asm fptan __asm fstp st(0) __asm ret }
extern "C" __declspec(naked) void __cdecl _CIatan() { __asm fld1 __asm fpatan __asm ret }
extern "C" __declspec(naked) void __cdecl _CIatan2() { __asm fpatan __asm ret }

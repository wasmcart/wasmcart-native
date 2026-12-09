/*
 * glibc 2.38's C23 entry points, for a player linked against an older glibc.
 *
 * libnode.a is compiled against glibc 2.38 or newer headers, which redirect
 * strtol, strtoul, strtoll, strtoull, sscanf, vsscanf and fscanf to
 * __isoc23_* symbols (versioned GLIBC_2.38). The Linux release links against
 * glibc 2.34 so it runs on every distribution from that one on; there those
 * symbols do not exist, so they are defined here.
 *
 * C23 changed two things in them: strto* with base 0 or 2 accepts a 0b/0B
 * prefix, and the scanf family's %i accepts one and %b is binary. The strto*
 * wrappers below keep the prefix rule. The scanf wrappers call the C99
 * functions: a 0b number or a %b conversion reads as in C99 (libnode uses
 * neither; its scanf calls read /proc files).
 *
 * With glibc 2.38 or newer headers this file is empty and glibc's own
 * functions are used.
 */
#if defined(__linux__)
#include <features.h> /* defines __GLIBC__ on glibc */
#if defined(__GLIBC__) && !__GLIBC_PREREQ(2, 38)

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

/* Where a C23 binary number starts in s for this base, or NULL. */
static const char *binary_digits(const char *s, int base) {
    if (base != 0 && base != 2) return NULL;
    while (isspace((unsigned char)*s)) s++;
    if (*s == '+' || *s == '-') s++;
    if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B') && (s[2] == '0' || s[2] == '1')) return s + 2;
    return NULL;
}

/* Parse "[ws][sign]0b<digits>" in base 2 with the C99 function F. */
#define C23_STRTO(name, type, F)                                         \
    type name(const char *restrict s, char **restrict end, int base);    \
    type name(const char *restrict s, char **restrict end, int base) {   \
        const char *digits = binary_digits(s, base);                     \
        if (!digits) return F(s, end, base);                             \
        const char *p = s;                                               \
        while (isspace((unsigned char)*p)) p++;                          \
        int negative = *p == '-';                                        \
        type v = F(digits, end, 2);                                      \
        return negative ? (type)(0 - v) : v;                             \
    }

C23_STRTO(__isoc23_strtol, long, strtol)
C23_STRTO(__isoc23_strtoul, unsigned long, strtoul)
C23_STRTO(__isoc23_strtoll, long long, strtoll)
C23_STRTO(__isoc23_strtoull, unsigned long long, strtoull)

int __isoc23_vsscanf(const char *restrict s, const char *restrict fmt, va_list ap);
int __isoc23_vsscanf(const char *restrict s, const char *restrict fmt, va_list ap) {
    return vsscanf(s, fmt, ap);
}

int __isoc23_sscanf(const char *restrict s, const char *restrict fmt, ...);
int __isoc23_sscanf(const char *restrict s, const char *restrict fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsscanf(s, fmt, ap);
    va_end(ap);
    return n;
}

int __isoc23_fscanf(FILE *restrict f, const char *restrict fmt, ...);
int __isoc23_fscanf(FILE *restrict f, const char *restrict fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vfscanf(f, fmt, ap);
    va_end(ap);
    return n;
}

#endif
#endif

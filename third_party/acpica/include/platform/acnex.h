/* ACPICA platform header for the Nex kernel (i386, freestanding, non-preemptive, single CPU) */
#ifndef __ACNEX_H__
#define __ACNEX_H__
#define ACPI_MACHINE_WIDTH          32
#define ACPI_USE_SYSTEM_CLIBRARY
#define ACPI_USE_DO_WHILE_0
#define ACPI_USE_LOCAL_CACHE
#define ACPI_DEBUG_OUTPUT_OFF
#define ACPI_NO_METHOD_EXECUTION_OFF
#define ACPI_DIV_64_BY_32(n_hi,n_lo,d32,q32,r32) \
    do { __asm__ ("divl %2" : "=a"(q32), "=d"(r32) : "r"(d32), "0"(n_lo), "1"(n_hi)); } while (0)
#define ACPI_SHIFT_RIGHT_64(n_hi,n_lo) \
    do { (n_lo) >>= 1; (n_lo) |= ((n_hi) & 1) << 31; (n_hi) >>= 1; } while (0)
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#define ACPI_INLINE inline
#define ACPI_UINTPTR_T uintptr_t
#define ACPI_SPINLOCK void *
#define ACPI_SEMAPHORE void *
#define ACPI_MUTEX void *
#define ACPI_CPU_FLAGS unsigned int
#define ACPI_FREE(a) AcpiOsFree(a)
#define ACPI_ACQUIRE_GLOBAL_LOCK(GLptr, Acq) do { Acq = 1; } while (0)
#define ACPI_RELEASE_GLOBAL_LOCK(GLptr, Pend) do { Pend = 0; } while (0)
#define ACPI_FLUSH_CPU_CACHE() __asm__ volatile("wbinvd":::"memory")
#define COMPILER_DEPENDENT_INT64 long long
#define COMPILER_DEPENDENT_UINT64 unsigned long long
/* string / memory functions come from the kernel library */
void *memcpy(void *d, const void *s, size_t n); void *memset(void *d, int c, size_t n); void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n); size_t strlen(const char *s); int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n); char *strcpy(char *d, const char *s); char *strcat(char *d, const char *s);
char *strncpy(char *d, const char *s, size_t n); char *strchr(const char *s, int c);
char *strncat(char *d, const char *s, size_t n); char *strstr(const char *h, const char *n); char *strrchr(const char *s, int c);
#ifndef toupper
static inline int toupper(int c){ return (c>='a'&&c<='z')?c-32:c; }
static inline int tolower(int c){ return (c>='A'&&c<='Z')?c+32:c; }
static inline int isdigit(int c){ return c>='0'&&c<='9'; }
static inline int isxdigit(int c){ return isdigit(c)||(c>='a'&&c<='f')||(c>='A'&&c<='F'); }
static inline int isupper(int c){ return c>='A'&&c<='Z'; }
static inline int islower(int c){ return c>='a'&&c<='z'; }
static inline int isalpha(int c){ return isupper(c)||islower(c); }
static inline int isalnum(int c){ return isalpha(c)||isdigit(c); }
static inline int isspace(int c){ return c==' '||(c>=9&&c<=13); }
static inline int isprint(int c){ return c>=32&&c<127; }
#endif
#endif

/**
 * @file furi_port_prefix.h
 * Force-included into every Momentum source, never into ESP-IDF ones
 *
 * Allocator: Furi's malloc returns zeroed memory and crashes instead of returning NULL,
 * and code all over the firmware depends on both. ESP-IDF drivers expect the standard
 * behaviour, so the libc symbols are left alone.
 *
 * Console: with FURI_PORT_STDIO the standard streams belong to the thread, which is how the
 * CLI gets the output of its commands. fbt does the same with --wrap at link time, that
 * would also catch ESP-IDF.
 *
 * Random numbers: newlib starts every task with the same seed.
 *
 * Function-like macros on purpose, __attribute__((malloc)) must stay intact. `free` is an
 * object-like one instead: some structs have members of this name, those get renamed
 * everywhere alike.
 */
#pragma once

#ifndef __ASSEMBLER__

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#ifdef __cplusplus
/* These name the functions that become macros below */
#include <cstdio>
#include <cstdlib>
#endif

/* A newlib internal that Furi uses in its headers, picolibc (ESP-IDF 6) lacks it */
#ifndef _ATTRIBUTE
#define _ATTRIBUTE(attrs) __attribute__(attrs)
#endif

/* mlib configuration, same outcome as in fbt builds: those define NDEBUG, which removes
 * the contracts. The ESP-IDF assert() still compiles its argument with NDEBUG, and some
 * of the contracts do not compile. CMake cannot pass function-like macros. */
#define M_MEMORY_FULL(x) abort()
#define M_ASSERT(expr)   ((void)0)

#ifdef __cplusplus
extern "C" {
#endif

void* furi_port_malloc(size_t size);
void* furi_port_calloc(size_t count, size_t size);
void* furi_port_realloc(void* ptr, size_t size);
void furi_port_free(void* ptr);
char* furi_port_strdup(const char* str);

#ifdef __cplusplus
}
#endif

#undef strdup

#define malloc(size)        furi_port_malloc(size)
#define calloc(count, size) furi_port_calloc(count, size)
#define realloc(ptr, size)  furi_port_realloc(ptr, size)
#define strdup(str)         furi_port_strdup(str)
#define free                furi_port_free

/* Used to tell built-in icons from those of asset packs, and to shorten addresses in the
 * log. Flash and PSRAM share this window. */
#define FLASH_BASE (0x3C000000UL)
#define FLASH_SIZE (0x02000000UL)
#define SRAM_BASE  FLASH_BASE

#ifdef FURI_PORT_STDIO

#include <stdio.h>
#include <print/wrappers.h>

#undef putc
#undef putchar
#undef getc
#undef getchar

#define printf(...)           __wrap_printf(__VA_ARGS__)
#define puts(str)             __wrap_puts(str)
#define putchar(ch)           __wrap_putchar(ch)
#define putc(ch, stream)      __wrap_putc(ch, stream)
#define fflush(stream)        __wrap_fflush(stream)
#define fgetc(stream)         __wrap_fgetc(stream)
#define getc(stream)          __wrap_getc(stream)
#define getchar()             __wrap_getchar()
#define fgets(str, n, stream) __wrap_fgets(str, n, stream)
#define ungetc(ch, stream)    __wrap_ungetc(ch, stream)

/* Not for C++, whose headers call std::rand() */
#ifndef __cplusplus
int furi_port_rand(void); /* furi_hal_core.c */

#define rand()      furi_port_rand()
#define random()    ((long)furi_port_rand())
#define srand(seed) ((void)(seed))
#endif

#endif

#endif

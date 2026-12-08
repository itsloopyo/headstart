/* SPDX-License-Identifier: LicenseRef-Headstart */
/* Copyright (c) 2026 itsloopyo */

/* MinHook compiles only the decoder of the architecture it is built for:
   hde64 into a 64-bit build, hde32 into a 32-bit one. Discovery decodes both:
   the tests and dunia_scan run as 64-bit programs and read the 32-bit builds'
   code (Far Cry 2, Far Cry 3 Blood Dragon), and the 32-bit backend links the
   64-bit builds' decoders. Each decoder is plain C that reads bytes and
   depends on nothing of the host, so the missing one is compiled here. */
#if defined(_M_X64)
#define __i386__ 1
#include "hde/hde32.c"
#elif defined(_M_IX86)
#define __x86_64__ 1
#include "hde/hde64.c"
#endif

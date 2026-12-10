// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// scripts/seh-guard-check.mjs's self-test: every line marked "want" must be found, and no other.
// Never compiled.

struct S { int f; };

int Probe(unsigned long long p, int* out, const char* name) {
    __try {
#if !defined(__clang__)
        int x = 0;
#elif defined(_M_X64)
        int x = *reinterpret_cast<int*>(p);  // want
#endif
        int y = reinterpret_cast<S*>(p)->f;  // want
        int z = reinterpret_cast<int*>(p)[1];  // want
        int w = *(reinterpret_cast<int*>(p));  // want
        int v = *(int* const*)p ? 1 : 0;  // want
        int u = memcmp((void*)p, "abcd", 4);  // want
        __movsb((unsigned char*)p, (const unsigned char*)p, 4);  // want
        int t = ((S*)p)->f + ((int*)p)[2];  // want
        int s = (reinterpret_cast<S*>(p))->f;  // want
        *static_cast<int*>(out) = 1;  // want
        out[0] = *const_cast<int*>(reinterpret_cast<const int*>(p));  // want
        std::memcpy(out, reinterpret_cast<const void*>(p), 4);  // want
        std::memset(out, 0, 4);  // want
        int r = static_cast<int>(strlen(name)) + bcmp(out, name, 4);  // want
        _InterlockedIncrement(reinterpret_cast<volatile long*>(p));  // want
        _mm_storeu_ps(reinterpret_cast<float*>(p), _mm_loadu_ps(reinterpret_cast<const float*>(p)));  // want
        __stosb(reinterpret_cast<unsigned char*>(p), 0, 4);  // want
        void* field = rt::FieldAddress(reinterpret_cast<void*>(p), 8);  // want
        if (out) *reinterpret_cast<int*>(p) = 1;  // want
        else *reinterpret_cast<int*>(p) = 2;  // want
        while (out) *(int*)p = 3;  // want
        int q = *(reinterpret_cast<const char*>(p) + 1);  // want
        int o2 = (reinterpret_cast<const int*>(p) - 1)[0];  // want
        int m = strcmp(name, "") + strncmp(reinterpret_cast<const char*>(p), "a", 1);  // want
        const void* c = memchr(reinterpret_cast<const void*>(p), 0, 8);  // want
        __builtin_memcpy(out, reinterpret_cast<const void*>(p), 4);  // want
        if (out && reinterpret_cast<S*>(p)->f) return 1;  // want
        const void* l = &reinterpret_cast<S* const*>(p)[0]->f;  // want
        const void* l2 = &(reinterpret_cast<T*>(p))->next->f;  // want
        float h = (float)*reinterpret_cast<double*>(p);  // want
        int g2 = *(4 + reinterpret_cast<const int*>(p));  // want
        return x + y + z + w + v + u + t + s + r
            + *reinterpret_cast<const int*>(p + 4);  // want
    } __except (1) {
        return 0;
    }
}

#ifdef __clang__
int Clang(unsigned long long p) {
    __try {
        return *reinterpret_cast<int*>(p);  // want
    } __except (1) {
        return 0;
    }
}
#else
int Msvc(unsigned long long p) {
    __try {
        return *reinterpret_cast<int*>(p);
    } __except (1) {
        return 0;
    }
}
#endif

#if defined(_M_IX86)
#ifndef __clang__
#else
int Nested(unsigned long long p) {
    __try {
        return *(volatile int*)p;  // want
    } __except (1) {
        return 0;
    }
}
#endif
#endif

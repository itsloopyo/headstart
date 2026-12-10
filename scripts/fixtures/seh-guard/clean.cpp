// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// scripts/seh-guard-check.mjs's self-test: nothing in here may be found. Never compiled.

struct S { int f; };

int Clean(unsigned long long p, int* out, const float* scale, int n) {
    int local[4] = {};
    __try {
        // In a comment: *reinterpret_cast<int*>(p) and memcpy(a, b, 4).
        const char* text = "*reinterpret_cast<int*>(p) memcpy(";
        int a = CU_SEH_LOAD(reinterpret_cast<const int*>(p));
        CU_SEH_STORE(reinterpret_cast<int*>(p), a);
        CU_SEH_MEMCPY(out, reinterpret_cast<const void*>(p), 4);
        int b = CU_SEH_MEMCMP(reinterpret_cast<const void*>(p), text, 4);
        int c = 2 * static_cast<int>(scale[0]) * n;
        int d = n * (int)scale[1];
        void* q = reinterpret_cast<void*>(p);
        int e = static_cast<int>(sizeof(int*)) * a;
        int f = *static_cast<int*>(out);  // seh-ok: the caller's own buffer
        local[0] = b;
        void* g = RT_SEH_FIELD(q, 8);
        auto h = [](float* size) { return size; };
        int i = CU_SEH_LOAD(&reinterpret_cast<const S*>(p)->f);
        const int* j = &reinterpret_cast<const int*>(p)[3];
        int k = static_cast<int>(sizeof(*reinterpret_cast<S*>(p)));
        using L = decltype(reinterpret_cast<S*>(p)->f);
        if (out) a = a * n;
        int m = (a) * n + (n) - 1;
        const S* r = Get(reinterpret_cast<char*>(p) + 8)->self;
        const int* o = &reinterpret_cast<S*>(p)[1].f;
#if defined(__clang__)
        return g_scan(p, n);
#else
        for (int i = 0; i < n; ++i) a += reinterpret_cast<const int*>(p)[i];
        std::memcpy(out, reinterpret_cast<const void*>(p), 4);
        return _InterlockedOr8(reinterpret_cast<volatile char*>(p), 1);
#endif
    } __except (1) {
        return 0;
    }
}

int Msvc(unsigned long long p) {
    __try {
#if !defined(__clang__) && defined(_M_X64)
        return *reinterpret_cast<int*>(p);
#elif !defined(__clang__)
        return *(int*)p;
#endif
        return 0;
    } __except (1) {
        return 0;
    }
}

int NoTry(unsigned long long p) {
    int x = *reinterpret_cast<int*>(p);
    std::memcpy(&x, reinterpret_cast<const void*>(p), 4);
    return x;
}

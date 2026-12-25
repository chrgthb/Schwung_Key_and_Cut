/*
 * The few C++ runtime symbols this module needs, so it does not link libstdc++.
 * A static libstdc++ from a current toolchain wants a newer glibc than Move's
 * 2.34, and the module would then fail to load.
 */
#include <cstdlib>
#include <new>

void *operator new(std::size_t size) {
    void *p = std::malloc(size ? size : 1);
    if (!p) std::abort();
    return p;
}

void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

namespace std {
[[noreturn]] void __throw_length_error(const char *) { std::abort(); }
}

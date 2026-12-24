// SPDX-License-Identifier: GPL-3.0-or-later
// Every C++ allocation starts zeroed, so core members without an initialiser
// have one defined start value. LINKCORE_HEAP_FILL=<byte> fills with that byte
// instead: a probe for whether any output depends on such a member.
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>

namespace
{
int FillByte()
{
    static const int fill = []
    {
        const char* s = std::getenv("LINKCORE_HEAP_FILL");
        return s ? static_cast<int>(std::strtoul(s, nullptr, 0) & 0xFF) : 0;
    }();
    return fill;
}

void* Allocate(std::size_t n, std::size_t align)
{
    if (!n) n = 1;
    const int fill = FillByte();
    void* p;
    if (align <= alignof(std::max_align_t))
    {
        // calloc leaves fresh pages untouched, so large objects stay non-resident until used.
        p = fill ? std::malloc(n) : std::calloc(1, n);
        if (p && fill) std::memset(p, fill, n);
    }
    else
    {
        n = (n + align - 1) / align * align;
        p = std::aligned_alloc(align, n);
        if (p) std::memset(p, fill, n);
    }
    if (!p) throw std::bad_alloc();
    return p;
}
}

void* operator new(std::size_t n) { return Allocate(n, 1); }
void* operator new[](std::size_t n) { return Allocate(n, 1); }
void* operator new(std::size_t n, std::align_val_t a) { return Allocate(n, static_cast<std::size_t>(a)); }
void* operator new[](std::size_t n, std::align_val_t a) { return Allocate(n, static_cast<std::size_t>(a)); }

void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { std::free(p); }

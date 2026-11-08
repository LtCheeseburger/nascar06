#include "kernel/memory.h"
#include <cstdio>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed: %s\n", #x); return 1; } } while (0)
int main() {
    CHECK(mem::Init());
    auto* b = mem::Base();
    b[mem::kContiguousBase + 123] = 0x5a;
    CHECK(b[mem::kWriteCombineBase + 123] == 0x5a);
    constexpr uint32_t a = 0x100000;
    CHECK(mem::Commit(a, 4096));
    CHECK(mem::Commit(a + 4096, 4096));
    b[a] = 17;
    b[a + 4096] = 23;
    mem::Decommit(a, 4096);
    CHECK(!mem::IsCommitted(a));
    CHECK(mem::IsCommitted(a + 4096));
    CHECK(b[a + 4096] == 23);
    CHECK(mem::Commit(a, 4096));
    CHECK(b[a] == 0);
    mem::Decommit(a, 8192);
    CHECK(mem::Commit(a + 4096, 4096));
    CHECK(b[a + 4096] == 0);
    std::puts("physical aliases and guest subpage commit/decommit passed");
}

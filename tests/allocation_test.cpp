// allocation_test.cpp: once a Regex has warmed up, searching must not allocate any memory.
//
// An allocation can take a lock or ask the operating system for memory, so it is a common cause
// of the rare slow call. This program replaces operator new to count them.
#include <gtest/gtest.h>

#include <cstdlib>
#include <new>
#include <string>

#include "kleene/regex.h"

static size_t allocations = 0;

void* operator new(size_t size) {
    ++allocations;
    if (void* memory = std::malloc(size)) return memory;
    throw std::bad_alloc();
}
void* operator new(size_t size, const std::nothrow_t&) noexcept {
    ++allocations;
    return std::malloc(size);
}
void operator delete(void* memory) noexcept {
    std::free(memory);
}
void operator delete(void* memory, size_t) noexcept {
    std::free(memory);
}

namespace {

const std::string kLine = "10.1.2.3 - - [02/Jul/2019:13:42:00 +0000] \"GET /api/users HTTP/1.1\"";
const std::string kNoMatch = "no address and no date here";

// The first calls may allocate: they build DFA states, and the Pike VM's two lists of threads
// both have to grow to the size they need. After that, no call may.
template <typename Search>
size_t allocations_when_warm(Search search) {
    for (int i = 0; i < 4; ++i) search();
    const size_t before = allocations;
    search();
    return allocations - before;
}

TEST(Allocations, NoneWhenWarm) {
    for (const std::string pattern :
         {R"((\d+)\.(\d+)\.(\d+)\.(\d+))", R"((\d{2})/(\w{3})/(\d{4}))", R"(\b(GET|POST) (\S+))"}) {
        SCOPED_TRACE(pattern);
        const kleene::Regex regex(pattern);
        kleene::Match match;
        bool found = false, found_wrongly = false;
        EXPECT_EQ(allocations_when_warm([&] {
                      found = regex.is_match(kLine) && regex.search(kLine, match);
                      found_wrongly = regex.search(kNoMatch, match) || regex.full_match(kLine);
                  }),
                  0u);
        EXPECT_TRUE(found);
        EXPECT_FALSE(found_wrongly);
        EXPECT_EQ(allocations_when_warm([&] { regex.count_all(kLine); }), 0u);
        // Here the result itself has to be allocated: one vector of groups.
        EXPECT_EQ(allocations_when_warm([&] { regex.search(kLine); }), 1u);
    }
}

TEST(Allocations, ReusedMatchHoldsTheNewResultOnly) {
    const kleene::Regex regex("(a)|(b)");
    kleene::Match match;
    ASSERT_TRUE(regex.search("xa", match));
    ASSERT_TRUE(regex.search("b", match));
    EXPECT_EQ(match, regex.search("b"));
    EXPECT_FALSE(regex.search("c", match));
}

}  // namespace

// workspace.h: the memory that searches write to, kept apart for each thread.
//
// Pipeline: none. This sits between the public API (regex.cpp) and the engines.
//
// The compiled programs never change, so threads can share them freely. The engines' working
// memory does change: the DFA adds states while it searches. The first version had one DFA per
// Regex behind one mutex. With 8 threads that was slower than with 1, because the lock itself,
// and the cache line it lives in, travelled between the cores on every call.
//
// Now a Regex has many workspaces, and each thread has its own favourite. The lock is still
// there, but normally nobody else wants it, and taking a free lock that is already in this
// core's cache is cheap.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>

#include "dfa.h"
#include "pikevm.h"
#include "program.h"
#include "two_pass.h"

namespace kleene {

// Everything one search needs to write to. Keeping it means that later searches don't allocate.
struct Workspace {
    LazyDFA dfa;
    PikeVM vm;
    PikeVM full_match_vm;
    std::optional<TwoPass> two_pass;  // only find_all and count_all need it, and only rarely
    Slots slots;

    Workspace(const Program& program, const Program& full_match_program)
        : dfa(program, kDefaultDfaBudget), vm(program), full_match_vm(full_match_program) {}
};

class WorkspacePool {
public:
    // Both programs must outlive the pool.
    WorkspacePool(const Program& program, const Program& full_match_program)
        : program_(program), full_match_program_(full_match_program) {}

    // Calls use(workspace) with a workspace that nobody else is using.
    template <typename Use>
    auto with(Use use) {
        const Claim claim = claim_slot();
        std::unique_ptr<Workspace>& workspace = claim.slot->workspace;
        if (!workspace) workspace = std::make_unique<Workspace>(program_, full_match_program_);
        try {
            return use(*workspace);
        } catch (...) {
            // Out of memory in the middle of an update. Don't let the next search see that.
            workspace.reset();
            throw;
        }
    }

private:
    // More threads than this can share a Regex, but then some have to wait for each other. The
    // limit also bounds the memory: each workspace has its own DFA cache of up to 8 MB.
    static constexpr size_t kNumSlots = 32;

    // Aligned to a cache line, so that locking one slot doesn't slow down its neighbours.
    struct alignas(64) Slot {
        std::mutex mutex;
        std::unique_ptr<Workspace> workspace;  // created when it is first needed
    };
    struct Claim {
        Slot* slot;
        std::unique_lock<std::mutex> lock;
    };

    // Numbers the threads 0, 1, 2, ... in the order in which they first search for something.
    static size_t thread_number() {
        static std::atomic<size_t> next = 0;
        thread_local const size_t number = next++;
        return number;
    }

    // The thread's own slot, or else the next one that is free. Two threads can have the same
    // favourite if the program has started more than kNumSlots of them.
    Claim claim_slot() {
        const size_t favourite = thread_number() % kNumSlots;
        for (size_t i = 0; i < kNumSlots; ++i) {
            Slot& slot = slots_[(favourite + i) % kNumSlots];
            std::unique_lock lock(slot.mutex, std::try_to_lock);
            if (lock) return {&slot, std::move(lock)};
        }
        Slot& slot = slots_[favourite];  // all are busy, so wait
        return {&slot, std::unique_lock(slot.mutex)};
    }

    const Program& program_;
    const Program& full_match_program_;
    std::array<Slot, kNumSlots> slots_;
};

}  // namespace kleene

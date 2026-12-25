// pcre2.cpp: adapter for PCRE2, with or without the JIT compiler and its default limits.
//
// Lengths are always passed explicitly, because a zero byte is an ordinary byte in a
// string_view. Each pattern has one match_data block, which is reused for every search.
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include <cstdint>

#include "engine.h"

namespace {

std::string message(int code) {
    PCRE2_UCHAR buffer[256];
    pcre2_get_error_message(code, buffer, sizeof buffer);
    return reinterpret_cast<const char*>(buffer);
}

class Pcre2 : public RegexEngine {
public:
    Pcre2(const std::string& pattern, bool jit, bool raise_limits) {
        int error = 0;
        PCRE2_SIZE offset = 0;
        // DOLLAR_ENDONLY: without it, '$' would also match before a final newline.
        code_ = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pattern.data()), pattern.size(),
                              PCRE2_DOLLAR_ENDONLY, &error, &offset, nullptr);
        if (!code_) throw std::invalid_argument("pcre2: " + message(error));
        if (jit && pcre2_jit_compile(code_, PCRE2_JIT_COMPLETE) != 0) {
            throw std::runtime_error("pcre2: the JIT is not available");
        }
        match_data_ = pcre2_match_data_create_from_pattern(code_, nullptr);
        context_ = pcre2_match_context_create(nullptr);
        if (raise_limits) {
            pcre2_set_match_limit(context_, UINT32_MAX);
            pcre2_set_depth_limit(context_, UINT32_MAX);
            pcre2_set_heap_limit(context_, UINT32_MAX);
        }
    }
    ~Pcre2() override {
        pcre2_match_context_free(context_);
        pcre2_match_data_free(match_data_);
        pcre2_code_free(code_);
    }
    Pcre2(const Pcre2&) = delete;
    Pcre2& operator=(const Pcre2&) = delete;

    bool is_match(std::string_view text) override { return match(text, 0); }

    size_t count_all(std::string_view text) override {
        return count_with(text, [&](std::string_view s, size_t pos, size_t& begin, size_t& end) {
            if (!match(s, pos)) return false;
            const PCRE2_SIZE* bounds = pcre2_get_ovector_pointer(match_data_);
            begin = bounds[0];
            end = bounds[1];
            return true;
        });
    }

    size_t captures(std::string_view text) override {
        if (!match(text, 0)) return 0;
        const PCRE2_SIZE* bounds = pcre2_get_ovector_pointer(match_data_);
        size_t sum = 0;
        for (uint32_t i = 0; i < 2 * pcre2_get_ovector_count(match_data_); ++i) {
            if (bounds[i] != PCRE2_UNSET) sum += bounds[i];
        }
        return sum;
    }

private:
    bool match(std::string_view text, size_t pos) {
        const int result = pcre2_match(code_, reinterpret_cast<PCRE2_SPTR>(text.data()),
                                       text.size(), pos, 0, match_data_, context_);
        if (result >= 0) return true;
        if (result == PCRE2_ERROR_NOMATCH) return false;
        throw LimitHit(message(result));  // MATCHLIMIT, DEPTHLIMIT, JIT_STACKLIMIT, ...
    }

    pcre2_code* code_ = nullptr;
    pcre2_match_data* match_data_ = nullptr;
    pcre2_match_context* context_ = nullptr;
};

}  // namespace

std::unique_ptr<RegexEngine> make_pcre2(const std::string& pattern, bool jit, bool raise_limits) {
    return std::make_unique<Pcre2>(pattern, jit, raise_limits);
}

// A tiny test helper (no test framework needed): TEST registers a case, CHECK and CHECK_EQ record failures,
// and RunAll prints PASS/FAIL per case and returns the number of failed cases.
#pragma once

#include <cmath>
#include <cstdio>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace check {

struct Case { const char* name; std::function<void()> fn; };
inline std::vector<Case>& Cases() { static std::vector<Case> c; return c; }
inline int& Failures() { static int n = 0; return n; }
struct Register { Register(const char* n, std::function<void()> f) { Cases().push_back({n, std::move(f)}); } };

inline void Fail(const char* file, int line, const std::string& what) {
    ++Failures();
    std::printf("    %s:%d: %s\n", file, line, what.c_str());
}

template <typename T> std::string Show(const T& v) { std::ostringstream o; o << v; return o.str(); }
inline std::string Show(const std::wstring& v) { return std::string(v.begin(), v.end()); }
inline std::string Show(const wchar_t* v) { return Show(std::wstring(v ? v : L"(null)")); }

inline int RunAll() {
    int failed = 0;
    for (const auto& c : Cases()) {
        const int before = Failures();
        c.fn();
        const bool ok = Failures() == before;
        if (!ok) ++failed;
        std::printf("%s %s\n", ok ? "PASS" : "FAIL", c.name);
    }
    std::printf("%d of %d test cases failed\n", failed, (int)Cases().size());
    return failed;
}

}  // namespace check

#define CHECK_CAT2(a, b) a##b
#define CHECK_CAT(a, b) CHECK_CAT2(a, b)
#define TEST(name) \
    static void CHECK_CAT(test_, __LINE__)(); \
    static check::Register CHECK_CAT(reg_, __LINE__)(name, CHECK_CAT(test_, __LINE__)); \
    static void CHECK_CAT(test_, __LINE__)()
#define CHECK(cond) do { if (!(cond)) check::Fail(__FILE__, __LINE__, "CHECK(" #cond ")"); } while (0)
#define CHECK_EQ(a, b) do { const auto& va_ = (a); const auto& vb_ = (b); if (!(va_ == vb_)) \
    check::Fail(__FILE__, __LINE__, std::string(#a " == " #b ": ") + check::Show(va_) + " vs " + check::Show(vb_)); } while (0)
#define CHECK_NEAR(a, b, eps) do { const double va_ = (a), vb_ = (b); if (std::fabs(va_ - vb_) > (eps)) \
    check::Fail(__FILE__, __LINE__, std::string(#a " ~ " #b ": ") + check::Show(va_) + " vs " + check::Show(vb_)); } while (0)

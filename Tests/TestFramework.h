#pragma once

#include <sstream>
#include <string>

/** Minimal test framework, so that the project does not need another dependency. */
namespace test
{

using Function = void (*)();

struct Registration
{
    Registration (const char* suite, const char* name, Function function);
};

/** Thrown by REQUIRE to abandon the current test. */
struct Abandon {};

bool report (bool passed, const std::string& description, const char* file, int line);

template <typename A, typename B>
bool checkEqual (const A& actual, const B& expected, const char* description, const char* file, int line)
{
    if (actual == expected)
        return report (true, {}, file, line);

    std::ostringstream text;
    text << description << "  (actual: " << actual << ", expected: " << expected << ")";
    return report (false, text.str(), file, line);
}

/** Runs the tests of one suite, or all of them if it is empty. Returns the process exit code. */
int run (const std::string& suite);

} // namespace test

#define CRAY_JOIN_(a, b) a##b
#define CRAY_JOIN(a, b) CRAY_JOIN_ (a, b)

#define TEST_CASE(suite, name) \
    static void CRAY_JOIN (testFunction, __LINE__)(); \
    static const ::test::Registration CRAY_JOIN (testRegistration, __LINE__) (suite, name, &CRAY_JOIN (testFunction, __LINE__)); \
    static void CRAY_JOIN (testFunction, __LINE__)()

#define CHECK(condition)            ::test::report (static_cast<bool> (condition), #condition, __FILE__, __LINE__)
#define CHECK_EQ(actual, expected)  ::test::checkEqual ((actual), (expected), #actual " == " #expected, __FILE__, __LINE__)
#define REQUIRE(condition)          do { if (! CHECK (condition)) throw ::test::Abandon(); } while (false)

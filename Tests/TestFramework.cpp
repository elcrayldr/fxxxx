#include "TestFramework.h"

#include <exception>
#include <iostream>
#include <vector>

namespace test
{

namespace
{
    struct Case
    {
        const char* suite;
        const char* name;
        Function function;
    };

    std::vector<Case>& getCases()
    {
        static std::vector<Case> cases;
        return cases;
    }

    int failuresInCase = 0;
}

Registration::Registration (const char* suite, const char* name, Function function)
{
    getCases().push_back ({ suite, name, function });
}

bool report (bool passed, const std::string& description, const char* file, int line)
{
    if (! passed)
    {
        ++failuresInCase;
        std::cout << "    FAILED " << file << ":" << line << "  " << description << std::endl;
    }

    return passed;
}

int run (const std::string& suite)
{
    int executed = 0, failed = 0;

    for (const auto& testCase : getCases())
    {
        if (! suite.empty() && suite != testCase.suite)
            continue;

        ++executed;
        failuresInCase = 0;
        std::cout << "[ RUN  ] " << testCase.suite << ": " << testCase.name << std::endl;

        try
        {
            testCase.function();
        }
        catch (const Abandon&)
        {
        }
        catch (const std::exception& e)
        {
            report (false, std::string ("unexpected exception: ") + e.what(), __FILE__, __LINE__);
        }

        if (failuresInCase > 0)
            ++failed;

        std::cout << (failuresInCase > 0 ? "[ FAIL ] " : "[  OK  ] ") << testCase.name << std::endl;
    }

    std::cout << executed << " tests, " << failed << " failed" << std::endl;

    // A misspelt suite name must not look like a success.
    return executed == 0 || failed > 0 ? 1 : 0;
}

} // namespace test

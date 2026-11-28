// A tiny test harness: each tests/*.cpp is a program; CHECK failures are counted and printed,
// and main returns non-zero if any failed.
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "core/program_environment.h"

#ifdef __linux__
#include <unistd.h>
#endif

namespace check {
inline int& failures() { static int n = 0; return n; }
inline int& passes() { static int n = 0; return n; }
inline const char* testDir() {  // the test plugins' folder (make test sets it)
    const char* d = environment::readProgramVariable("TEST_PLUGINS");
    return d ? d : "build/test-plugins";
}
// Tests leave GitHub alone: each main window would ask it for updates, and its 60 questions an hour per network
// address are shared with the real program (spent, the program says "Couldn't check")
inline const bool noUpdateCheck = setenv("EXBIT_NO_UPDATE_CHECK", "1", 0) == 0;
// and Discord alone: Discord status is on by default, and a Discord running on this computer would show what a
// test does to its friends (tests/test_discord_presence.cpp talks to a fake Discord of its own)
inline const bool noDiscord = setenv("EXBIT_NO_DISCORD", "1", 0) == 0;
// every check passed: a stamp beside the program (<program>.passed), so the pre-push hook can leave out a test that
// already passed on the code and data it has now (tools/passed_already.sh); Linux only (where the hook runs)
inline void markPassed() {
#ifdef __linux__
    char self[4096];
    ssize_t length = readlink("/proc/self/exe", self, sizeof self - 1);
    if (length <= 0) return;
    self[length] = 0;
    if (FILE* stamp = fopen((std::string(self) + ".passed").c_str(), "w")) fclose(stamp);
#endif
}
}  // namespace check

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (cond) {                                                                 \
            check::passes()++;                                                      \
        } else {                                                                    \
            check::failures()++;                                                    \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                           \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                                          \
    do {                                                                                               \
        double _a = (a), _b = (b);                                                                     \
        if (std::fabs(_a - _b) <= (tol)) {                                                             \
            check::passes()++;                                                                         \
        } else {                                                                                       \
            check::failures()++;                                                                       \
            fprintf(stderr, "%s:%d: CHECK_NEAR failed: %s = %g, %s = %g\n", __FILE__, __LINE__, #a, _a, #b, _b); \
        }                                                                                              \
    } while (0)

#define TEST_MAIN_END()                                                                   \
    do {                                                                                  \
        printf("%d passed, %d failed\n", check::passes(), check::failures());              \
        if (!check::failures()) check::markPassed();                                      \
        return check::failures() ? 1 : 0;                                                 \
    } while (0)

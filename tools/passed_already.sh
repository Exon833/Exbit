#!/bin/sh
# Has the test program $1 already passed on the code and data it has now? Yes when it left a stamp when it last
# passed ($1.passed: tests/check.h's TEST_MAIN_END writes it when every check passed) and nothing changed since then
# reaches it: the files under src/, tests/, data/, tools/ and the Makefile newer than the stamp, put through
# tools/affected_tests.sh (what a change reaches: the .d files; data, tools and the Makefile reach every test). A
# test program relinked because some other code changed is still done. The pre-push hook (make test-affected) runs
# only the tests this says no for.
stamp="$1.passed"
[ -f "$stamp" ] || exit 1
changed=$(find src tests data tools Makefile -type f -newer "$stamp" ! -name '*.passed' -print 2>/dev/null | head -n 1)
[ -n "$changed" ] || exit 0
reached=$(find src tests data tools Makefile -type f -newer "$stamp" ! -name '*.passed' -print0 2>/dev/null |
    xargs -0 tools/affected_tests.sh --) || exit 1
! printf '%s\n' "$reached" | grep -qxF "$1"

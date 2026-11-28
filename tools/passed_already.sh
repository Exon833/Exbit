#!/bin/sh
# Has the test program $1 already passed on the code and data it has now? Yes when its stamp ($1.passed, which
# tests/check.h's TEST_MAIN_END writes when every check passed) is newer than the program and than everything the
# program reads as it runs: the program's data, the tests' own files, the test plugins and the Wine hosts. The
# pre-push hook (make test-affected) runs only the tests this says no for: the ones not done since they last changed.
stamp="$1.passed"
[ -f "$stamp" ] && [ "$stamp" -nt "$1" ] || exit 1
newer=$(find data tests build/test-plugins exbit-wine-host exbit-wine-host.so exbit-wine-host32 exbit-wine-host32.so \
    wine32 build/winefix -newer "$stamp" -print 2>/dev/null | head -n 1)
[ -z "$newer" ]

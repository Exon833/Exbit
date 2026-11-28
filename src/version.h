// Which program this is, and where its updates are published (version.py, update_check.py).
//
// Releases are numbered MAJOR.FEATURE.FIX (VERSION: the Makefile passes -DEXBIT_VERSION="$(cat VERSION)";
// raised with every push to main). The GitHub repository's main branch is the program: a build also knows
// the commit it was built from (COMMIT: the Makefile passes
// -DEXBIT_COMMIT="$(git rev-parse HEAD)"; "" when it was built outside a git checkout), and the
// update notice under the master row compares it with the main branch on GitHub.
#pragma once

#ifndef EXBIT_VERSION
#define EXBIT_VERSION "0.0.0"
#endif
#ifndef EXBIT_COMMIT
#define EXBIT_COMMIT ""
#endif

namespace version {
constexpr const char* COMMIT = EXBIT_COMMIT;  // the commit this program was built from, or ""
constexpr const char* REPOSITORY = "Exon833/Exbit";  // on GitHub: its main branch is the program
constexpr const char* VERSION = EXBIT_VERSION;  // the release's version, MAJOR.FEATURE.FIX
}  // namespace version

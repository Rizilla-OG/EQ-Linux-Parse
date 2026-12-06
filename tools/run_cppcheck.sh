#!/bin/sh
# Runs cppcheck over our sources and prints one line per finding
# (file:line|rule|severity|message); no output = clean.
# Usage: tools/run_cppcheck.sh [source files...]   (none: the whole repo)
# With files (the pre-commit hook), whole-program checks are left out.
# The bundled Dear ImGui (thirdparty/) is never checked, nor read: its headers
# make the run minutes instead of seconds.
cd "$(dirname "$0")/.." || exit 1
partial=""
if [ $# -gt 0 ]; then
	partial="--suppress=unusedFunction --suppress=unmatchedSuppression"
else
	set -- app src tools tests
fi
cppcheck -j "$(nproc)" --enable=all --inconclusive --library=posix --std=c++17 \
  --check-level=exhaustive --suppress=missingIncludeSystem --inline-suppr \
  --suppress=missingInclude -D__linux__ -D__GNUC__ \
  -I src -I app -i thirdparty \
  --template='{file}:{line}|{id}|{severity}|{message}' $partial "$@" 2>&1 >/dev/null \
  | grep -vE "^Checking|files checked|^nofile|checkersReport|thirdparty/"
exit 0

#!/bin/sh
# The logger's build id (mk/app.mk BUILD_ID_H, src/app/proflog.c): the commit's short hash, "+" when src, mk or the
# Makefile have uncommitted changes. Prints one C line.
h=$(git rev-parse --short HEAD 2>/dev/null || echo unknown)
git diff --quiet HEAD -- src mk Makefile 2>/dev/null || h="$h+"
printf '#define NDS_BUILD_GIT "%s"\n' "$h"
# "autotest" (mk/tns.mk): the calculator autotest's own, which must tell two trees with changes apart too: the hash, and
# with changes "+" and 8 digits of them (files git does not know are not in it); more words are added as they are (-nopgo).
if [ "${1:-}" = autotest ]; then
    a=${h%+}
    if ! git diff --quiet HEAD -- src mk Makefile pgo 2>/dev/null; then a=$a+$(git diff HEAD -- src mk Makefile pgo | sha256sum | cut -c1-8); fi
    printf '#define AUTOTEST_BUILD "%s"\n' "$a${2:-}"
fi

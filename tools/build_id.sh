#!/bin/sh
# The logger's build id (mk/app.mk BUILD_ID_H, src/app/proflog.c): the commit's short hash, "+" when src, mk or the
# Makefile have uncommitted changes. Prints one C line.
h=$(git rev-parse --short HEAD 2>/dev/null || echo unknown)
git diff --quiet HEAD -- src mk Makefile 2>/dev/null || h="$h+"
printf '#define NDS_BUILD_GIT "%s"\n' "$h"

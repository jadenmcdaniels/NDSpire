# fast-gates: one compiler cache shared by every checkout (TESTING.md "Compiler cache"). On when ccache is on PATH
# (CCACHE=/path/to/ccache picks one, CCACHE= turns it off); without ccache the commands are exactly as before.
# The object files do not change: ccache only skips a compile whose preprocessed input, flags and compiler it has
# already seen. Only the -c compiles hit; links, the test binaries' one-command compile+link and -S runs go through
# uncached. Safe for many concurrent makes; the cache stays under CCACHE_MAXSIZE (ccache evicts the oldest).
CCACHE ?= $(shell command -v ccache 2>/dev/null)
ifneq ($(strip $(CCACHE)),)
export CCACHE_DIR ?= $(HOME)/nspire/build/ccache
export CCACHE_MAXSIZE ?= 8G
# Paths under the worktree are hashed relative to it, and the working directory is not hashed, so a second
# worktree at the same commit hits. -fdebug-prefix-map keeps the PC build's -g debug info free of the worktree's
# path (DW_AT_comp_dir "."), so an object made in one worktree is right in any other.
export CCACHE_BASEDIR := $(CURDIR)
export CCACHE_NOHASHDIR := 1
# nspire-gcc and nspire-g++ are scripts around arm-none-eabi-gcc: hash the real compiler's identity, not the script's
# mtime, so a toolchain update can never reuse an old object.
export CCACHE_COMPILERCHECK ?= %compiler% -v
PC_CC   ?= $(CCACHE) gcc
PC_CXX  ?= $(CCACHE) g++
ARM_CC  ?= $(CCACHE) arm-none-eabi-gcc
ARM_CXX ?= $(CCACHE) arm-none-eabi-g++
TNS_CC  ?= $(CCACHE) nspire-gcc
TNS_CXX ?= $(CCACHE) nspire-g++
PC_DEBUG_MAP := -fdebug-prefix-map=$(CURDIR)=.
endif

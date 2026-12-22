#!/bin/bash
# The compile of a profiled module in make tns (mk/pgo.mk PGO_CC, before the compiler in mk/tns.mk's recipes).
#   pgo_cc.sh strict -- COMPILER ARGS...        compile as given: a stale profile stops the build (RELEASE=1)
#   pgo_cc.sh lenient [ADD...] -- COMPILER ARGS...
#       the same; when GCC refuses the profile (-Werror=coverage-mismatch or -Werror=missing-profile: the module
#       changed, or another GCC version reads the counters), compile the whole module again without it, as PGO=0
#       would: ARGS less -dumpdir DIR and the words of $PGO_USE_FLAGS and -Wno-invalid-offsetof, plus ADD; and mark it
#   pgo_cc.sh report OBJ...                     name the modules built without their profile
#   pgo_cc.sh stale OBJ...                      only their names, on stdout, one line (empty: none)
# The mark is OBJ.nopgo beside the object; the module's next compile with its profile removes it.
mode=$1
shift
if [ "$mode" = report ] || [ "$mode" = stale ]; then
    stale=
    for o in "$@"; do [ -f "${o%.o}.nopgo" ] && stale="$stale $(basename "${o%.o}")"; done
    [ "$mode" = stale ] && { echo "${stale# }"; exit 0; }
    [ -z "$stale" ] && exit 0
    echo "warning: PGO: built without the profile in pgo/ (it does not match this source or GCC):$stale" >&2
    echo "warning: PGO: retrain it before a release (README \"Building from source\"); make tns RELEASE=1 stops on these" >&2
    exit 0
fi
add=()
while [ $# -gt 0 ] && [ "$1" != -- ]; do add+=("$1"); shift; done
shift
obj=
prev=
for a in "$@"; do [ "$prev" = -o ] && obj=$a; prev=$a; done
mark=${obj%.o}.nopgo
if [ "$mode" = strict ]; then
    "$@" || exit
    rm -f "$mark"
    exit 0
fi
err=$(mktemp "${TMPDIR:-/tmp}/pgo_cc.XXXXXX") || exit
trap 'rm -f "$err"' EXIT
"$@" 2>"$err"
rc=$?
pattern='\[-Werror=(coverage-mismatch|missing-profile)\]'
if [ $rc = 0 ] || ! grep -Eq "$pattern" "$err"; then
    cat "$err" >&2
    [ $rc = 0 ] && rm -f "$mark"
    exit $rc
fi
why=$(grep -Em1 "$pattern" "$err")
echo "warning: PGO: $obj: ${why#*error: }; compiling it without the profile" >&2
args=()
skip=0
for a in "$@"; do
    if [ $skip = 1 ]; then skip=0; continue; fi
    [ "$a" = -dumpdir ] && { skip=1; continue; }
    case " $PGO_USE_FLAGS -Wno-invalid-offsetof " in *" $a "*) continue ;; esac
    args+=("$a")
done
"${args[@]}" "${add[@]}" || exit
touch "$mark"

# Parse makefiles for target-specific variable assignments, preserving only
# enclosing ifeq/ifneq/ifdef/ifndef/else/endif blocks that contain one.
# Emits @NL@-delimited Make lines for $(eval $(value ...)) in mk/stamps.mk.

function ends_with_bs(s,    n, i) {
    n = 0
    for (i = length(s); i >= 1 && substr(s, i, 1) == "\\"; i--) n++
    return (n % 2) == 1
}

function strip_comment(s,    i, c, prev) {
    prev = ""
    for (i = 1; i <= length(s); i++) {
        c = substr(s, i, 1)
        if (c == "#" && prev != "\\") return substr(s, 1, i - 1)
        prev = (c == "\\" && prev == "\\") ? "" : c
    }
    return s
}

# Find first rule-separating ':' at paren depth 0 (not ':=' or '::'),
# returning 0 if an unparenthesised '=' appears first (ordinary assignment).
function find_rule_colon(s,    i, n, c, nx, pdepth) {
    pdepth = 0
    n = length(s)
    for (i = 1; i <= n; i++) {
        c = substr(s, i, 1)
        nx = (i < n) ? substr(s, i + 1, 1) : ""
        if (c == "$" && (nx == "(" || nx == "{")) {
            pdepth++
            i++
            continue
        }
        if (pdepth > 0) {
            if (c == ")" || c == "}") pdepth--
            continue
        }
        if (c == "=") return 0
        if (c == ":") {
            if (nx == "=" || nx == ":") return 0
            return i
        }
    }
    return 0
}

function emit_line(s) {
    if (depth == 0) {
        printf "%s@NL@", s
    } else {
        lines[depth, ++nlines[depth]] = s
    }
}

function process_logical(raw,    s, col, lhs, rhs, mods, rest, var, op, val, i) {
    if (raw ~ /^\t/) return

    if (in_define) {
        if (raw ~ /^[ \t]*endef([ \t]|#|$)/) in_define = 0
        return
    }
    if (raw ~ /^[ \t]*((override|export|private)[ \t]+)*define[ \t]/) {
        in_define = 1
        return
    }

    s = strip_comment(raw)
    sub(/^[ \t]+/, "", s)
    sub(/[ \t]+$/, "", s)
    if (s == "") return

    if (s ~ /^if(eq|neq|def|ndef)([ \t]|\()/) {
        depth++
        has_rule[depth] = 0
        nlines[depth] = 0
        lines[depth, ++nlines[depth]] = s
        return
    }
    if (s ~ /^else([ \t]|$)/) {
        if (depth > 0) lines[depth, ++nlines[depth]] = s
        return
    }
    if (s ~ /^endif([ \t]|$)/) {
        if (depth > 0) {
            lines[depth, ++nlines[depth]] = s
            if (has_rule[depth]) {
                if (depth > 1) {
                    has_rule[depth - 1] = 1
                    for (i = 1; i <= nlines[depth]; i++) {
                        lines[depth - 1, ++nlines[depth - 1]] = lines[depth, i]
                    }
                } else {
                    for (i = 1; i <= nlines[depth]; i++) {
                        printf "%s@NL@", lines[depth, i]
                    }
                }
            }
            nlines[depth] = 0
            depth--
        }
        return
    }

    col = find_rule_colon(s)
    if (col == 0) return

    lhs = substr(s, 1, col - 1)
    rhs = substr(s, col + 1)
    sub(/[ \t]+$/, "", lhs)
    sub(/^[ \t]+/, "", rhs)
    if (lhs == "" || rhs == "") return

    mods = ""
    rest = rhs
    while (match(rest, /^(override|export|private)[ \t]+/)) {
        mods = mods substr(rest, 1, RLENGTH)
        rest = substr(rest, RLENGTH + 1)
    }
    if (rest !~ /^[A-Za-z_][A-Za-z0-9_]*[ \t]*([+:?]?=|::=)/) return

    var = rest
    sub(/[ \t]*([+:?]?=|::=).*$/, "", var)
    rest = substr(rest, length(var) + 1)
    sub(/^[ \t]+/, "", rest)
    if (substr(rest, 1, 3) == "::=") {
        op = "::="
        val = substr(rest, 4)
    } else if (substr(rest, 2, 1) == "=") {
        op = substr(rest, 1, 2)
        val = substr(rest, 3)
    } else {
        op = "="
        val = substr(rest, 2)
    }
    sub(/^[ \t]+/, "", val)
    sub(/[ \t]+$/, "", val)

    if (depth > 0) has_rule[depth] = 1
    emit_line("_TSV_T := " lhs)
    emit_line("_TSV_V := " mods op " " val)
    emit_line("$(foreach _t,$(_TSV_T),$(eval $(call _STAMP_ADD_TSV," var ",$(_t))))")
}

function finish_file() {
    if (buf != "") {
        process_logical(buf)
        buf = ""
    }
    in_comment_cont = 0
    in_define = 0
    depth = 0
}

FNR == 1 {
    finish_file()
}

{
    if (buf == "") {
        if (in_comment_cont) {
            if (!ends_with_bs($0)) in_comment_cont = 0
            next
        }
        if ($0 ~ /^[ \t]*#/) {
            if (ends_with_bs($0)) in_comment_cont = 1
            next
        }
    }

    if (ends_with_bs($0)) {
        part = substr($0, 1, length($0) - 1)
        if (buf == "") {
            buf = part
        } else {
            if (buf !~ /^\t/) sub(/^[ \t]+/, "", part)
            buf = buf " " part
        }
        next
    }

    if (buf != "") {
        part = $0
        if (buf !~ /^\t/) sub(/^[ \t]+/, "", part)
        line = buf " " part
        buf = ""
    } else {
        line = $0
    }
    process_logical(line)
}

END {
    finish_file()
}

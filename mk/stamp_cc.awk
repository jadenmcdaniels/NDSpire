# Extract recipe lines from makefiles, joining backslash continuations and tracking the enclosing rule target.
# Optional awk vars: inc (target regex to include), exc (target regex to exclude);
#   kind: "" the lines that compile (or compile and link in one step) and the objcopy/ld -r lines behind them,
#         "link" those that link a program from its objects, "zehn" those that pack the calculator's program;
#   def: the compile lines inside that define block (a template of rules), and nothing else.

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
            if (nx == "=") return 0
            return i
        }
    }
    return 0
}

function wanted(cmd) {
    if (kind == "link") return cmd ~ /\$\((PC_LINK|ARM_LINK|TNS_LD)\)/
    if (kind == "zehn") return cmd ~ /(^|[ \t;@])(genzehn|make-prg)[ \t]/
    if (cmd ~ / -S /) return 0
    return cmd ~ / -c / || cmd ~ /(\$\((PC|ARM|TNS)_(CC|CXX)\)|nspire-gcc|gcc|g\+\+)([ \t].*)? -o / || cmd ~ /^arm-none-eabi-(objcopy|ld) /
}

function print_recipe(raw,    cmd) {
    cmd = raw
    sub(/^\t+/, "", cmd)
    gsub(/[ \t]+/, " ", cmd)
    sub(/[ \t]+$/, "", cmd)
    if (cmd !~ /^[@+-]*#/ && wanted(cmd)) print cmd
}

function process_logical(raw,    s, col, rhs) {
    if (in_define) {
        if (raw ~ /^[ \t]*endef([ \t]|#|$)/) in_define = 0
        else if (in_def && raw ~ /^\t/) print_recipe(raw)
        return
    }
    if (raw ~ /^[ \t]*((override|export|private)[ \t]+)*define[ \t]/) {
        in_define = 1
        s = raw
        sub(/^[ \t]*((override|export|private)[ \t]+)*define[ \t]+/, "", s)
        sub(/[ \t:+?=#].*$/, "", s)
        in_def = def != "" && s == def
        return
    }

    if (raw ~ /^\t/) {
        if (def != "") return
        if (inc == "" && target ~ /(^|[ \t])calc-nn([ \t]|$)/) return
        if (exc != "" && target ~ exc) return
        if (inc != "" && target !~ inc) return
        print_recipe(raw)
        return
    }

    s = strip_comment(raw)
    sub(/^[ \t]+/, "", s)
    sub(/[ \t]+$/, "", s)
    if (s == "") return
    if (s ~ /^(if(eq|neq|def|ndef)|else|endif|include|-include|sinclude)([ \t]|\(|$)/) return

    col = find_rule_colon(s)
    if (col == 0) return

    rhs = substr(s, col + 1)
    sub(/^[ \t]+/, "", rhs)
    # Ignore target-specific variable assignments (they do not start a recipe block)
    if (rhs ~ /^((override|export|private)[ \t]+)*[A-Za-z_][A-Za-z0-9_]*[ \t]*([+:?]?=|::=)/) return

    target = substr(s, 1, col - 1)
    sub(/[ \t]+$/, "", target)
}

function finish_file() {
    if (buf != "") {
        process_logical(buf)
        buf = ""
    }
    in_comment_cont = 0
    in_define = 0
    target = ""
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
            sub(/^[ \t]+/, "", part)
            buf = buf " " part
        }
        next
    }

    if (buf != "") {
        part = $0
        sub(/^[ \t]+/, "", part)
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

#!/usr/bin/env bash
# Zeta test driver.
#
# Usage:
#   tests/test.sh                run all cases under tests/
#   tests/test.sh PATH...        run only the given files or directories
#
# Environment:
#   ZETA    path to the zeta executable (default: build/bin/zeta, then $PATH)
#
# A case is a .zt file. Files under "cpp/" and files whose name starts with
# "mod" are skipped. Each case is executed as "zeta <args> <file>" without
# changing the working directory and passes when the process exits with 0.
#
# Test parameters may be declared in leading "//" comments of the .zt file,
# one "KEY: value" per line:
#   // IO:file.io      stdin / expected stdout stored in a sibling .io file
#   // ARGS: a b       interpreter arguments; declare it again to add another
#                     round with a different argument set, every round must pass
#
# An .io file holds
#   ^^input:
#   ... lines fed to stdin ...
#   ^^output:
#   ... expected stdout, compared line by line until end of file ...
#
# stderr of every round is forwarded to the console, stdout is captured.
# Comparison ignores line-ending differences: both "\n" and "\r\n" delimit lines.

set -uo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(dirname -- "$SCRIPT_DIR")"
TESTS_DIR="$SCRIPT_DIR"

trim() {
    local s="$1"
    s="${s#"${s%%[![:space:]]*}"}"
    s="${s%"${s##*[![:space:]]}"}"
    printf '%s' "$s"
}

# Compares two files line by line, treating "\n" and "\r\n" as line delimiters.
compare_lines() {
    local file_a="$1" file_b="$2" line
    local -a lines_a=() lines_b=()
    while IFS= read -r line || [[ -n "$line" ]]; do
        line="${line%$'\r'}"
        lines_a+=("$line")
    done < "$file_a"
    while IFS= read -r line || [[ -n "$line" ]]; do
        line="${line%$'\r'}"
        lines_b+=("$line")
    done < "$file_b"
    if [[ ${#lines_a[@]} -ne ${#lines_b[@]} ]]; then
        printf 'line count differs: %d != %d' "${#lines_a[@]}" "${#lines_b[@]}"
        return 1
    fi
    local i
    for ((i = 0; i < ${#lines_a[@]}; i++)); do
        if [[ "${lines_a[i]}" != "${lines_b[i]}" ]]; then
            printf 'line %d differs' "$((i + 1))"
            return 1
        fi
    done
    return 0
}

# ---------------------------------------------------------------- executable
ZETA_BIN="${ZETA:-}"
if [[ -z "$ZETA_BIN" ]]; then
    for candidate in "$ROOT_DIR/build/bin/zeta" "$ROOT_DIR/build/zeta" "$ROOT_DIR/zeta"; do
        if [[ -x "$candidate" ]]; then
            ZETA_BIN="$candidate"
            break
        fi
    done
fi
if [[ -z "$ZETA_BIN" ]]; then
    ZETA_BIN="$(command -v zeta 2>/dev/null || true)"
fi
if [[ -z "$ZETA_BIN" || ! -x "$ZETA_BIN" ]]; then
    printf 'error: zeta executable not found, build the project or set ZETA=/path/to/zeta\n' >&2
    exit 2
fi

# ------------------------------------------------------------------- colors
if [[ -t 1 ]]; then
    C_PASS=$'\033[32m'
    C_FAIL=$'\033[31m'
    C_DIM=$'\033[2m'
    C_OFF=$'\033[0m'
else
    C_PASS=""
    C_FAIL=""
    C_DIM=""
    C_OFF=""
fi

# ------------------------------------------------------------------- targets
if [[ $# -gt 0 ]]; then
    targets=("$@")
else
    targets=("$TESTS_DIR")
fi

files=()
for target in "${targets[@]}"; do
    if [[ ! -e "$target" ]]; then
        printf 'error: no such file or directory: %s\n' "$target" >&2
        exit 2
    fi
    if [[ -d "$target" ]]; then
        while IFS= read -r found; do
            files+=("$found")
        done < <(find "$target" -type f -name '*.zt' ! -path '*/cpp/*' ! -name 'mod*' | LC_ALL=C sort)
    else
        files+=("$target")
    fi
done

# ---------------------------------------------------------------------- run
total=0
passed=0
failed=0

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

printf '%szeta: %s%s\n\n' "$C_DIM" "$ZETA_BIN" "$C_OFF"

for file in "${files[@]}"; do
    total=$((total + 1))

    dir="$(dirname -- "$file")"
    rel="$file"
    if [[ "$file" == "$ROOT_DIR/"* ]]; then
        rel="${file#"$ROOT_DIR"/}"
    fi

    work="$TMP_DIR/$total"
    mkdir -p "$work"

    # ----------------------------------------------------------- parse header
    io_file=""
    args_sets=()

    while IFS= read -r line || [[ -n "$line" ]]; do
        line="${line%$'\r'}"
        if [[ "$line" =~ ^[[:space:]]*//[[:space:]]*(IO|ARGS)[[:space:]]*:[[:space:]]*(.*)$ ]]; then
            case "${BASH_REMATCH[1]}" in
                IO)
                    io_file="$(trim "${BASH_REMATCH[2]}")"
                    ;;
                ARGS)
                    one="$(trim "${BASH_REMATCH[2]}")"
                    [[ -n "$one" ]] && args_sets+=("$one")
                    ;;
            esac
        elif [[ "$line" =~ ^[[:space:]]*$ || "$line" =~ ^[[:space:]]*// ]]; then
            continue
        else
            break
        fi
    done < "$file"

    if [[ ${#args_sets[@]} -eq 0 ]]; then
        args_sets=("")
    fi

    # ------------------------------------------------------------ stdin/stdout
    stdin_path="/dev/null"
    expected_out=""
    fail_reasons=()

    if [[ -n "$io_file" ]]; then
        io_path="$dir/$io_file"
        if [[ ! -f "$io_path" ]]; then
            fail_reasons+=("missing IO file: $io_file")
        elif ! grep -q '^\^\^output:' "$io_path"; then
            fail_reasons+=("IO file has no ^^output: section: $io_file")
        else
            stdin_path="$work/stdin"
            expected_out="$work/expected"
            awk '/^\^\^output:/{exit} f{print} /^\^\^input:/{f=1}' "$io_path" > "$stdin_path"
            sed -n '/^\^\^output:/,$p' "$io_path" | sed '1d' > "$expected_out"
        fi
    fi

    # ------------------------------------------------------------------ rounds
    ok=1
    label=""
    if [[ ${#args_sets[@]} -gt 1 ]]; then
        label="[ARGS: %s] "
    fi

    for argset in "${args_sets[@]}"; do
        cmd=("$ZETA_BIN")
        if [[ -n "$argset" ]]; then
            read -r -a extra <<< "$argset"
            cmd+=("${extra[@]}")
        fi
        cmd+=("$file")

        out="$work/stdout"
        err="$work/stderr"

        "${cmd[@]}" <"$stdin_path" >"$out" 2>"$err"
        rc=$?

        cat "$err" >&2

        tag=""
        if [[ -n "$label" ]]; then
            tag="$(printf "$label" "$argset")"
        fi

        if [[ $rc -ne 0 ]]; then
            ok=0
            fail_reasons+=("${tag}exit code $rc, expected 0")
        fi
        if [[ -n "$expected_out" ]]; then
            detail=""
            if ! detail="$(compare_lines "$out" "$expected_out")"; then
                ok=0
                fail_reasons+=("${tag}stdout differs from expected ($detail)")
            fi
        fi
    done

    # ---------------------------------------------------------------- verdict
    if [[ $ok -eq 1 ]]; then
        passed=$((passed + 1))
        printf '%sPASS%s %s\n' "$C_PASS" "$C_OFF" "$rel"
    else
        failed=$((failed + 1))
        printf '%sFAIL%s %s\n' "$C_FAIL" "$C_OFF" "$rel"
        for reason in "${fail_reasons[@]}"; do
            printf '     %s\n' "$reason"
        done
    fi
done

# -------------------------------------------------------------------- summary
printf '\n'
status=0
if [[ $failed -eq 0 ]]; then
    printf '%sPASS%s %d %spassed%s, 0 failed (%d total)\n' "$C_PASS" "$C_OFF" "$passed" "$C_PASS" "$C_OFF" "$total"
else
    printf '%sFAIL%s %d passed, %d %sfailed%s (%d total)\n' \
        "$C_FAIL" "$C_OFF" "$passed" "$failed" "$C_FAIL" "$C_OFF" "$total"
    status=1
fi

# ------------------------------------------------------------------- cpp test
CPP_TEST_BIN="$ROOT_DIR/build/bin/cpp_interop_test"
if [[ -x "$CPP_TEST_BIN" ]]; then
    printf '\n'
    "$CPP_TEST_BIN" || status=1
fi

exit $status

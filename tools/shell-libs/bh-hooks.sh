# License: Apache 2.0 without attribution need.
#
# Generic shell hook registry (`bh_hook`, `bh_hook_add`, `bh_hook_run`,
# `bh_hook_variable`, `bh_hooks_cleanup`). Reusable standalone without
# `build-handler.sh`: when `build-handler.sh` (or `bh-waiter.sh`) is loaded,
# its error/waiter helpers are used; otherwise standalone fallbacks apply.


# _bh_hook_error <message> [line]
_bh_hook_error() {
    if command -v bh_error >/dev/null 2>&1; then
        bh_error "$@"
    fi
    printf 'error: %s\n' "$1" 1>&2
    exit 1
}

# _bh_hook_var_into <stage>
#
# Sets `_bh_hook_var` to the variable name of <stage> in pure shell without
# spawning `tr` in a subshell (see `bh_hook_variable`).
_bh_hook_var_into() {
    _bhv_in=$1
    _bhv_out=
    while [ -n "$_bhv_in" ]; do
        case "$_bhv_in" in
            *-*)
                _bhv_head=${_bhv_in%%-*}
                case "$_bhv_head" in
                    *[!A-Za-z0-9]*)
                        _bhv_rest=${_bhv_in#?}
                        case "$_bhv_in" in
                            [A-Za-z0-9]*) _bhv_out=$_bhv_out${_bhv_in%"$_bhv_rest"} ;;
                            *)            _bhv_out=${_bhv_out}_ ;;
                        esac
                        _bhv_in=$_bhv_rest
                        ;;
                    *)
                        _bhv_out=${_bhv_out}${_bhv_head}_
                        _bhv_in=${_bhv_in#*-}
                        ;;
                esac
                ;;
            *[!A-Za-z0-9]*)
                _bhv_rest=${_bhv_in#?}
                case "$_bhv_in" in
                    [A-Za-z0-9]*) _bhv_out=$_bhv_out${_bhv_in%"$_bhv_rest"} ;;
                    *)            _bhv_out=${_bhv_out}_ ;;
                esac
                _bhv_in=$_bhv_rest
                ;;
            *)
                _bhv_out=$_bhv_out$_bhv_in
                _bhv_in=
                ;;
        esac
    done
    _bh_hook_var=BH_HOOKS_$_bhv_out
}

# bh_hook_variable <stage>
#
# Prints the name of the variable that lists the hook functions of <stage>:
# `BH_HOOKS_` plus <stage>, each character a name cannot hold turned into `_`
# (`args-parsed` -> `BH_HOOKS_args_parsed`).
bh_hook_variable() {
    _bh_hook_var_into "$1"
    printf '%s' "$_bh_hook_var"
}

# bh_hook <stage> <<'}'
#     <code>
# }
#
# Runs <code>, read from the here-document, at <stage>, after the code that
# earlier hooks added for that stage. The here-document ends at a line holding
# only `}`, hence a hook reads like a block, and its quoted `'}'` keeps <code>
# as written. <code> becomes the body of a function of its own right away
# (hence a syntax error stops the shell here), which runs in the caller's own
# shell (the variables it sets stay set); the stage keeps only the function's
# name (see bh_hook_add).
bh_hook() {
    if [ -t 0 ]; then
        _bh_hook_error "bh_hook $1: give the hook's code as a here-document"
    fi
    _bhh_code=
    while IFS= read -r _bhh_line || [ -n "$_bhh_line" ]; do
        _bhh_code="${_bhh_code:+$_bhh_code
}$_bhh_line"
    done
    [ -n "$_bhh_code" ] || return 0
    _bh_hook_count=$((${_bh_hook_count:-0} + 1))
    _bhh_function=_bh_hook_$_bh_hook_count
    # A syntax error in <code> stops the shell right here.
    eval "$_bhh_function() {
$_bhh_code
}"
    bh_hook_add "$1" "$_bhh_function"
}

# bh_hook_add <stage> <function>
#
# Adds <function>, defined beforehand, to the hooks of <stage>: its name goes
# on a line of its own in the stage's variable (see bh_hook_variable); it runs
# just like the code that bh_hook adds.
bh_hook_add() {
    _bh_hook_var_into "$1"
    eval "_bha_hooks=\${$_bh_hook_var:-}"
    _bha_hooks="${_bha_hooks:+$_bha_hooks
}$2"
    eval "$_bh_hook_var=\$_bha_hooks"
}

# _bh_hook_tail_follows_pid
#
# Probes whether `tail` accepts `--pid`, delegating to `bh_tail_follows_pid`
# when `build-handler.sh` is loaded so the probe result is shared.
_bh_hook_tail_follows_pid() {
    if command -v bh_tail_follows_pid >/dev/null 2>&1; then
        bh_tail_follows_pid
        return $?
    fi
    if [ -z "${_bh_tail_pid:-}" ]; then
        if tail -s 0.05 --pid=$$ -n 0 /dev/null > /dev/null 2>&1; then
            _bh_tail_pid=1
        else
            _bh_tail_pid=0
        fi
        export _bh_tail_pid
    fi
    [ "$_bh_tail_pid" = 1 ]
}

# _bh_hook_stop_stream_fallback
#
# Standalone stream teardown used when `bh-waiter.sh` is not loaded.
_bh_hook_stop_stream_fallback() {
    if command -v _bh_hook_stop_stream >/dev/null 2>&1; then
        _bh_hook_stop_stream
        return $?
    fi
    [ -n "${_bhr_waiter:-}" ] || return 0
    kill "$_bhr_waiter" 2>/dev/null || kill -9 "$_bhr_waiter" 2>/dev/null || true
    wait "$_bhr_waiter" 2>/dev/null || true
    if [ -n "${_bhr_tail:-}" ]; then
        wait "$_bhr_tail" 2>/dev/null || true
    fi
    _bhr_waiter=
    _bhr_tail=
}

# bh_hooks_cleanup
#
# Removes the per-shell cached hook temp directory when owned by the current
# process. Call from an EXIT trap when using cached temp dirs (`_bh_strict_active=1`
# or `BH_HOOKS_CACHE_TMP=1`).
bh_hooks_cleanup() {
    if [ "${_bh_hook_owner:-}" = "$$" ] && [ -n "${_bh_hook_tmpdir:-}" ]; then
        rm -rf "$_bh_hook_tmpdir"
        _bh_hook_tmpdir=
    fi
}

# bh_hook_run <stage>
#
# Runs the functions of the hooks of <stage>, in the order they were added, in
# the caller's own shell (the variables they set stay set). What each one prints
# is its result: it shows as it comes, and BH_HOOK_RESULT holds it afterwards,
# hence the next hook can build on it (BH_HOOK_RESULT is empty for the first).
# Non-streaming stages capture directly to a file to avoid spawning background
# stream processes; set `BH_HOOK_STREAM=1` (or stage `build-deps`) to stream
# live output as the hook runs.
bh_hook_run() {
    BH_HOOK_RESULT=
    _bh_hook_var_into "$1"
    eval "_bhr_hooks=\${$_bh_hook_var:-}"
    [ -n "$_bhr_hooks" ] || return 0
    _bhr_stream_mode=direct
    case "$1" in
        build-deps) _bhr_stream_mode=live ;;
    esac
    [ "${BH_HOOK_STREAM:-0}" -ne 1 ] || _bhr_stream_mode=live
    if [ "$_bhr_stream_mode" = direct ]; then
        if [ "${_bh_strict_active:-0}" -eq 1 ] || [ "${BH_HOOKS_CACHE_TMP:-0}" -eq 1 ]; then
            if [ -z "${_bh_hook_tmpdir:-}" ] || [ ! -d "$_bh_hook_tmpdir" ]; then
                _bh_hook_tmpdir=$(mktemp -d)
                _bh_hook_owner=$$
            fi
            _bhr_dir=$_bh_hook_tmpdir
            _bhr_cleanup=0
        else
            _bhr_dir=$(mktemp -d)
            _bhr_cleanup=1
        fi
        _bhr_depth=$((${_bhr_depth:-0} + 1))
        _bhr_file=$_bhr_dir/r.${BASHPID:-$$}.$_bhr_depth
        for _bhr_function in $_bhr_hooks; do
            : > "$_bhr_file"
            _bhr_status=0
            "$_bhr_function" > "$_bhr_file" || _bhr_status=$?
            if [ -s "$_bhr_file" ]; then
                BH_HOOK_RESULT=$(cat "$_bhr_file")
                cat "$_bhr_file"
            else
                BH_HOOK_RESULT=
            fi
            if [ "$_bhr_status" -ne 0 ]; then
                case $- in
                    *e*)
                        _bhr_depth=$((_bhr_depth - 1))
                        [ "$_bhr_cleanup" -eq 0 ] || rm -rf "$_bhr_dir"
                        return "$_bhr_status"
                        ;;
                esac
            fi
        done
        _bhr_depth=$((_bhr_depth - 1))
        [ "$_bhr_cleanup" -eq 0 ] || rm -rf "$_bhr_dir"
        return 0
    fi
    _bhr_dir=$(mktemp -d)
    _bhr_stream=fifo
    case "$(uname -s)" in
        MINGW*|MSYS*|CYGWIN*)
            _bh_hook_tail_follows_pid && _bhr_stream=tail
            ;;
    esac
    if [ "$_bhr_stream" = tail ]; then
        # Streams through a regular file instead of `mkfifo`, since MSYS named
        # pipes can crash `tee` with an access violation.
        for _bhr_function in $_bhr_hooks; do
            : > "$_bhr_dir/result"
            sleep 86400 &
            _bhr_waiter=$!
            tail -n +1 -f -s 0.05 --pid="$_bhr_waiter" "$_bhr_dir/result" &
            _bhr_tail=$!
            _bhr_status=0
            "$_bhr_function" > "$_bhr_dir/result" || _bhr_status=$?
            _bh_hook_stop_stream_fallback
            if [ -s "$_bhr_dir/result" ]; then
                BH_HOOK_RESULT=$(cat "$_bhr_dir/result")
            else
                BH_HOOK_RESULT=
            fi
            if [ "$_bhr_status" -ne 0 ]; then
                case $- in
                    *e*) rm -rf "$_bhr_dir"; return "$_bhr_status" ;;
                esac
            fi
        done
    else
        # A hook writes into a FIFO, which `tee` shows and keeps; a pipe would
        # run the hook in a subshell instead, and lose the variables it sets.
        mkfifo "$_bhr_dir/output"
        for _bhr_function in $_bhr_hooks; do
            tee "$_bhr_dir/result" < "$_bhr_dir/output" &
            _bhr_tee=$!
            _bhr_status=0
            "$_bhr_function" > "$_bhr_dir/output" || _bhr_status=$?
            wait "$_bhr_tee"
            if [ -s "$_bhr_dir/result" ]; then
                BH_HOOK_RESULT=$(cat "$_bhr_dir/result")
            else
                BH_HOOK_RESULT=
            fi
            if [ "$_bhr_status" -ne 0 ]; then
                case $- in
                    *e*) rm -rf "$_bhr_dir"; return "$_bhr_status" ;;
                esac
            fi
        done
    fi
    rm -rf "$_bhr_dir"
}

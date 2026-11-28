# License: Apache 2.0 without attribution need.
#
# Waiter, cancellation, and error-guard helpers of `build-handler.sh`, which
# sources this file after its own helpers: safe waiter teardown on MSYS2
# (zombie detection when killing background sleepers) and error helpers that
# preserve user Ctrl+C cancellation (exit 130).


# Usage: cmd || bh_error_unless_canceled "message" [line]
#
# Calls bh_error on failure, unless the preceding command exited 130 (Ctrl+C),
# in which case exit 130 quietly without wrapping the cancellation in an error.
bh_error_unless_canceled() {
    if [ $? -eq 130 ]; then
        exit 130
    fi
    bh_error "$@"
}

# _bh_pid_zombie <pid>
#
# Succeeds when <pid> is already a zombie (`Z` state), so callers stopping a
# background waiter stop retrying `kill` and can move on to `wait`.
_bh_pid_zombie() {
    if [ -r "/proc/$1/stat" ] && IFS= read -r _bhpz_line < "/proc/$1/stat" 2>/dev/null; then
        case "$_bhpz_line" in
            *') Z '*) return 0 ;;
            *') '*)   return 1 ;;
        esac
    fi
    if [ -r "/proc/$1/status" ]; then
        while IFS= read -r _bhpz_line; do
            case "$_bhpz_line" in
                State:*Z*) return 0 ;;
                State:*)   return 1 ;;
            esac
        done < "/proc/$1/status" 2>/dev/null || return 1
        return 1
    fi
    case "$(ps -p "$1" -o stat= 2>/dev/null || true)" in
        *Z*) return 0 ;;
    esac
    return 1
}

# _bh_hook_stop_stream
#
# Stops the background waiter and tail stream started by `bh_hook_run` on
# Windows hosts, retrying past MSYS2 fork/exec signal drops while avoiding a
# spin if the waiter has already exited as a zombie.
_bh_hook_stop_stream() {
    [ -n "${_bhr_waiter:-}" ] || return 0
    # Retries `kill` while the waiter is alive because MSYS2 can drop a signal
    # delivered while `sleep` is still starting up after `fork`/`exec`;
    # stops once it becomes a zombie so an EXIT trap reaches `wait`.
    while kill -0 "$_bhr_waiter" 2>/dev/null; do
        _bh_pid_zombie "$_bhr_waiter" && break
        kill "$_bhr_waiter" 2>/dev/null || kill -9 "$_bhr_waiter" 2>/dev/null || true
    done
    wait "$_bhr_waiter" 2>/dev/null || true
    if [ -n "${_bhr_tail:-}" ]; then
        wait "$_bhr_tail" 2>/dev/null || true
    fi
    _bhr_waiter=
    _bhr_tail=
}

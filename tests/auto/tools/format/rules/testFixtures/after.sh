# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# CASE	shell-string.sh
printf '%s\n' "$value"

# CASE	shell-comments.sh
cat <<'END'
# ordinary heredoc text.
END
# Ordinary sentence.

# CASE	shell-blocks.sh
if [ "$ready" = yes ]; then
    echo ready
    while check; do
        echo retry
    done
else
    echo waiting
fi

# CASE	shell-heredoc-layout.sh
if true; then
    cat <<'END'
END
    echo done
fi

# CASE	shell-selected-lines.sh
if true; then
echo one
    echo two
fi

# CASE	shell-case-layout.sh
if true; then
    case "$value" in
        one) echo one ;;
    esac
fi

# CASE	shell-case-nested.sh
case "$value" in
    (one|two)
        if [ "$ready" = yes ]; then
            echo ready
        fi
        ;;
    *)
        echo other
        ;;
esac

# CASE	shell-bash-function.sh
#!/usr/bin/env bash
function choose {
    select item in a b; do
        echo "$item"
    done
}

# CASE	shell-case-final-arm.sh
case "$value" in
    one)
        echo one
esac

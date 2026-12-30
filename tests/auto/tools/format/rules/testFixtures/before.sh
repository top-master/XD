# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# CASE	shell-string.sh			0
printf '%s\n' "$value"

# CASE	shell-comments.sh	comment-case		0
cat <<'END'
# ordinary heredoc text.
END
# ordinary sentence.

# CASE	shell-blocks.sh	continuation-indent		0
if [ "$ready" = yes ]; then
echo ready
while check; do
echo retry
done
else
echo waiting
fi

# CASE	shell-heredoc-layout.sh	continuation-indent		0
if true; then
cat <<'END'
END
echo done
fi

# CASE	shell-selected-lines.sh	continuation-indent	3,3	0
if true; then
echo one
echo two
fi

# CASE	shell-case-layout.sh	continuation-indent		0
if true; then
case "$value" in
one) echo one ;;
esac
fi

# CASE	shell-case-nested.sh	continuation-indent		0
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

# CASE	shell-bash-function.sh	continuation-indent		0
#!/usr/bin/env bash
function choose {
select item in a b; do
echo "$item"
done
}

# CASE	shell-case-final-arm.sh	continuation-indent		0
case "$value" in
one)
echo one
esac

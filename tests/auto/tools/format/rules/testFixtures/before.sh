# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# CASE	shell-string.sh			0
printf '%s\n' "$value"

# CASE	shell-comments.sh	comment-case		0
cat <<'END'
# ordinary heredoc text.
END
# ordinary sentence.

# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# CASE	shell-string.sh
printf '%s\n' "$value"

# CASE	shell-comments.sh
cat <<'END'
# ordinary heredoc text.
END
# Ordinary sentence.

# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# CASE	php-string.php			0
<?php
$url = 'https://example.com/';

# CASE	php-comments.php	comment-case		0
<p># ordinary markup.</p>
<?php
// ordinary sentence.
$text = <<<'END'
// ordinary heredoc text.
END;
?>

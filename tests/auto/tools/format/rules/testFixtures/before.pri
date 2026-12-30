# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# CASE	qmake-include.pri			0
SOURCES += $$PWD/main.cpp

# CASE	qmake-condition.pri	condition-wrap		0
unix:debug|release {
}

# CASE	qmake-format-directive.pri	condition-wrap		0
# @formatter: off
unix:debug {
}
# @formatter: on
formatCheck:debug {
}

# CASE	qmake-expanded-condition.pri	condition-wrap		0
contains(CONFIG, "debug"):unix:SOURCES += $$PWD/main.cpp # Keep the source.

# CASE	qmake-commented-continuation.pri	condition-wrap		0
SOURCES += first \
# A comment does not end the continuation.
unix:debug

# CASE	qmake-negated-condition.pri	condition-wrap,not-space		0
isXD:!if(qt_static:qt_static_openssl) {
}

# CASE	qmake-negation-only.pri	not-space		0
unix:!debug {
}

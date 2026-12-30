# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# CASE	qmake-include.pri
SOURCES += $$PWD/main.cpp

# CASE	qmake-condition.pri
unix : debug | release {
}

# CASE	qmake-format-directive.pri
# @formatter: off
unix:debug {
}
# @formatter: on
formatCheck : debug {
}

# CASE	qmake-expanded-condition.pri
contains(CONFIG, "debug") : unix : SOURCES += $$PWD/main.cpp # Keep the source.

# CASE	qmake-commented-continuation.pri
SOURCES += first \
# A comment does not end the continuation.
unix:debug

# CASE	qmake-negated-condition.pri
isXD : ! if(qt_static : qt_static_openssl) {
}

# CASE	qmake-negation-only.pri
unix: ! debug {
}

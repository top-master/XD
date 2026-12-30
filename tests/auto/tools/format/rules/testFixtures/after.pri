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

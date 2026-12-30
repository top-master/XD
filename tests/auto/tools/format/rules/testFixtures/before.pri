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

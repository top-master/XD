# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# CASE	qmake-project.pro			0
TEMPLATE = app

# CASE	qmake-project-condition.pro	condition-wrap		0
unix:release {
    CONFIG += optimize
}

# CASE	qmake-block-layout.pro	continuation-indent		0
unix {
SOURCES += $${SOURCES}
win32 {
message("hello")
}
}

# CASE	qmake-selected-lines.pro	continuation-indent	3,3	0
unix {
SOURCES += one.cpp
SOURCES += two.cpp
}

# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# CASE	qmake-project.pro
TEMPLATE = app

# CASE	qmake-project-condition.pro
unix : release {
    CONFIG += optimize
}

# CASE	qmake-block-layout.pro
unix {
    SOURCES += $${SOURCES}
    win32 {
        message("hello")
    }
}

# CASE	qmake-selected-lines.pro
unix {
SOURCES += one.cpp
    SOURCES += two.cpp
}

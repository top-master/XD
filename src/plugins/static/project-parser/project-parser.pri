# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# Lists the qmake project reader (the files and the include folders qmake
# evaluates for a project and its subprojects) for `STATIC_PLUGINS`.
PLUGIN_HEADERS = project-parser.h
PLUGIN_SOURCES = project-parser.cpp
PLUGIN_QT = core
PLUGIN_DEPENDS =

STATIC_PLUGIN_DIR = $$PWD
include($$PWD/../manual.pri)

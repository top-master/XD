# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# A plugin's own project writes a descriptor. A consumer that includes the
# plugin's .pri directly adds its sources without that descriptor.
defined(staticPluginInclude, test) {
    !defined(staticPluginInclude_skip, var) {
        staticPluginInclude()
    }
    return()
}

defineTest(staticPluginInclude) {
    equals(_PRO_FILE_PWD_, $$STATIC_PLUGIN_DIR): return(true)
    staticPluginName = $$basename(STATIC_PLUGIN_DIR)
    staticPluginId = $$replace(staticPluginName, -, _)
    contains(STATIC_PLUGINS_ADDED, $$staticPluginId): return(true)
    !isEmpty(PLUGIN_QT) : !qt : \
        error("Static plugin $$staticPluginName needs Qt; add qt to CONFIG.")
    STATIC_PLUGINS_ADDED += $$staticPluginId
    INCLUDEPATH += $$STATIC_PLUGIN_DIR
    for(header, PLUGIN_HEADERS): HEADERS += $$STATIC_PLUGIN_DIR/$$header
    for(source, PLUGIN_SOURCES): SOURCES += $$STATIC_PLUGIN_DIR/$$source
    QT += $$PLUGIN_QT
    export(STATIC_PLUGINS_ADDED)
    export(INCLUDEPATH)
    export(HEADERS)
    export(SOURCES)
    export(QT)
    return(true)
}

!defined(staticPluginInclude_skip, var) {
    staticPluginInclude()
}

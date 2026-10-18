TEMPLATE = subdirs

SUBDIRS += static
# `src.pro` builds this category separately before the format tool.
static.CONFIG += no_default_target

load(qfeatures)
contains(QT_CONFIG, sql): SUBDIRS *= sqldrivers
qtHaveModule(network):!contains(QT_DISABLED_FEATURES, bearermanagement): SUBDIRS += bearer
qtHaveModule(gui) {
    SUBDIRS *= platforms platforminputcontexts platformthemes
    !contains(QT_DISABLED_FEATURES, imageformatplugin): SUBDIRS *= imageformats
    !android:!contains(QT_DISABLED_FEATURES, library): SUBDIRS *= generic
}
qtHaveModule(widgets): SUBDIRS *= styles

!winrt:!wince*:qtHaveModule(widgets):!contains(QT_DISABLED_FEATURES, printer) {
    SUBDIRS += printsupport
}

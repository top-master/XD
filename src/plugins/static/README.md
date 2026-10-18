# Static plugins

The static-plugins category (the contents of this directory) contains opt-in
plugins whose sources are compiled into the consuming project. Normal plugins
are prebuilt. Some normal plugins support `qt_static`; plugins in this directory
are always linked statically, even when they do not fully support `qt_static`.

To use a plugin, add its name to the project's `.pro` file:

```qmake
STATIC_PLUGINS += ignore-parser
```

A Qt project can use `QTPLUGIN_STATIC` instead. Build the `static` subproject
first: its plugin projects write the descriptors used by `STATIC_PLUGINS`.
The named plugin's dependencies are added automatically.

Alternatively, include the plugin's `.pri` directly in the project's `.pro`
file, using the path to the XD checkout:

```qmake
include($$XD_DIR/src/plugins/static/ignore-parser/ignore-parser.pri)
```

Direct inclusion adds the plugin's sources, headers, include path, Qt modules,
and dependencies without requiring a generated descriptor. Set `XD_DIR` to
the checkout path in the `.pro` file or its qmake configuration. These plugins
need Qt; a project that includes one must have `qt` in `CONFIG`.

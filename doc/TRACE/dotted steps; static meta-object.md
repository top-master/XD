A condition resolves each step after a `.`, such as `args.lineCount` or
`cfg.wrapMax`, while it compiles. A property answers an object the tool
already holds, so the compile reads that object. A zero-argument slot may
build the object it answers, so the compile reads the class that the slot's
return type names instead, through `QMetaType::metaObjectForType()` and
`Config::Scopes::member(const QMetaObject *, ...)`, and builds nothing.

The class must be registered so `QMetaType::type()` finds it by the return
type name that moc records, such as `FormatArgsArray*`. Without that
registration the step compiles as no member, the same as a name the class
lacks.

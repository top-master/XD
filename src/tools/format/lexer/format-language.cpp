// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./format-language.h"

#include <QtCore/QFileInfo>

namespace {

FormatLanguage::Id languageFromExtension(const QString & suffix)
{
    const QString lower = suffix.toLower();
    // Recognizes C and C++ header, source, and template extensions.
    if (lower == QLL("c")
        || lower == QLL("cc")
        || lower == QLL("cpp")
        || lower == QLL("cxx")
        || lower == QLL("c++")
        || lower == QLL("h")
        || lower == QLL("hh")
        || lower == QLL("hpp")
        || lower == QLL("hxx")
        || lower == QLL("h++")
        || lower == QLL("inl")
        || lower == QLL("tcc")
        || lower == QLL("txx")
    ) {
        return FormatLanguage::Cpp;
    }
    // Recognizes Objective-C and Objective-C++ source suffixes.
    if (lower == QLL("m") || lower == QLL("mm")) {
        return FormatLanguage::ObjectiveC;
    }
    if (lower == QLL("php")) {
        return FormatLanguage::Php;
    }
    if (lower == QLL("pro") || lower == QLL("pri")) {
        return FormatLanguage::Qmake;
    }
    if (lower == QLL("rs")) {
        return FormatLanguage::Rust;
    }
    // Recognizes Python source, stub, and GUI script suffixes.
    if (lower == QLL("py") || lower == QLL("pyi") || lower == QLL("pyw")) {
        return FormatLanguage::Python;
    }
    // Recognizes POSIX shell script file extensions.
    if (lower == QLL("sh")
        || lower == QLL("bash")
        || lower == QLL("zsh")
        || lower == QLL("ksh")
    ) {
        return FormatLanguage::Shell;
    }
    return FormatLanguage::Unknown;
}

FormatLanguage::Id languageFromShebang(const QByteArray & text)
{
    // Skips interpreter sniffing when `text` has no `#!` shebang header.
    if ( ! text.startsWith("#!")) {
        return FormatLanguage::Unknown;
    }
    const int newline = text.indexOf('\n');
    const QByteArray line = (newline >= 0 ? text.left(newline) : text)
        .toLower();
    // Matches Python interpreter shebangs such as `#!/usr/bin/env python3`.
    if (line.contains("python")) {
        return FormatLanguage::Python;
    }
    // Matches common Unix shell interpreter shebangs.
    if (line.contains("/sh")
        || line.contains("bash")
        || line.contains("zsh")
        || line.contains("ksh")
    ) {
        return FormatLanguage::Shell;
    }
    return FormatLanguage::Unknown;
}

} // namespace

/*!
    Detects the source language of the file at @a path from its suffix and, when
    the path has no known suffix, from any shebang line in @a text, falling back
    to C++ when no foreign script signature is present.
*/
FormatLanguage::Id FormatLanguageInfo::detect(
        const QString & path,
        const QByteArray & text)
{
    // Checks file suffix and well-known hash-comment filenames first.
    if ( ! path.isEmpty()) {
        const QFileInfo info(path);
        const FormatLanguage::Id bySuffix = languageFromExtension(
            info.suffix()
        );
        // Returns immediately when the extension maps to a known language.
        if (bySuffix != FormatLanguage::Unknown) {
            return bySuffix;
        }
        const QString fileName = info.fileName().toLower();
        // Treats CMake, Makefile, and gitignore scripts as hash-commented.
        if (fileName == QLL("cmakelists.txt")
            || fileName.endsWith(QLL(".cmake"))
            || fileName == QLL("makefile")
            || fileName == QLL(".gitignore")
        ) {
            return FormatLanguage::Shell;
        }
    }
    const FormatLanguage::Id byShebang = languageFromShebang(text);
    // Uses shebang-detected language when path suffix was absent or unknown.
    if (byShebang != FormatLanguage::Unknown) {
        return byShebang;
    }
    return FormatLanguage::Cpp;
}

/*!
    Returns the canonical display name for @a language.
*/
QString FormatLanguageInfo::name(FormatLanguage::Id language)
{
    // Maps each language enum to its display name string.
    switch (language) {
    case FormatLanguage::Cpp:
        return QString(QLL("C++"));
    case FormatLanguage::ObjectiveC:
        return QString(QLL("Objective-C"));
    case FormatLanguage::Python:
        return QString(QLL("Python"));
    case FormatLanguage::Rust:
        return QString(QLL("Rust"));
    case FormatLanguage::Shell:
        return QString(QLL("Shell"));
    case FormatLanguage::Php:
        return QString(QLL("PHP"));
    case FormatLanguage::Qmake:
        return QString(QLL("QMake"));
    case FormatLanguage::Generic:
        return QString(QLL("Generic"));
    case FormatLanguage::Unknown:
        break;
    }
    return QString(QLL("Unknown"));
}

/*!
    Describes the comment delimiters recognized for @a language.
*/
FormatCommentStyle FormatLanguageInfo::commentStyle(FormatLanguage::Id language)
{
    FormatCommentStyle style;
    style.supportsSlashLine = false;
    style.supportsSlashBlock = false;
    style.supportsHashLine = false;
    style.supportsTripleDocstring = false;

    // Enables comment delimiter families supported by `language`.
    switch (language) {
    case FormatLanguage::Cpp:
    case FormatLanguage::ObjectiveC:
    case FormatLanguage::Rust:
        style.supportsSlashLine = true;
        style.supportsSlashBlock = true;
        break;
    case FormatLanguage::Python:
        style.supportsHashLine = true;
        style.supportsTripleDocstring = true;
        break;
    case FormatLanguage::Shell:
    case FormatLanguage::Qmake:
        style.supportsHashLine = true;
        break;
    case FormatLanguage::Php:
        style.supportsSlashLine = true;
        style.supportsSlashBlock = true;
        style.supportsHashLine = true;
        break;
    case FormatLanguage::Generic:
    case FormatLanguage::Unknown:
        style.supportsSlashLine = true;
        style.supportsSlashBlock = true;
        style.supportsHashLine = true;
        break;
    }
    return style;
}

/*!
    Tells whether C-family AST layout rules apply to @a language.
*/
bool FormatLanguageInfo::supportsCodeFormatting(FormatLanguage::Id language)
{
    return language == FormatLanguage::Cpp
        || language == FormatLanguage::ObjectiveC;
}

/*!
    Tells whether @a path or its shebang in @a text identifies a shell script.
*/
bool FormatLanguageInfo::isShellScript(const QString &path,
                                       const QByteArray &text)
{
    return languageFromExtension(QFileInfo(path).suffix())
            == FormatLanguage::Shell
        || languageFromShebang(text) == FormatLanguage::Shell;
}

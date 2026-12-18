// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef CONFIG_ANALYZE_H
#define CONFIG_ANALYZE_H

#include <QtCore/QStringList>

namespace Config {
namespace Evaluator {

bool isBooleanProgram(const QStringList & program);

} // Namespace `Evaluator`.
} // Namespace `Config`.

#endif // CONFIG_ANALYZE_H

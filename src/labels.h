#pragma once

#include <QString>
#include <QStringList>

// The keys hints are spelled with: the home row first, then the easy
// reaches, then the rest, so the commonest labels are the easiest to type.
inline const QString kHintAlphabet = QStringLiteral("sadfjklewcmpghruiovntybxzq");

// `count` labels over `alphabet`, as short as they can be while no label is
// the start of another, so typing one never has to be confirmed.
QStringList hintLabels(int count, const QString &alphabet = kHintAlphabet);

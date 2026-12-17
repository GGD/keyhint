#pragma once

#include <QString>
#include <QStringList>

// `keyhint setup`: puts the three key bindings into the desktop's own
// config, so installing is one command and no file to edit by hand.
struct SetupResult {
    // The file written, or the one that already had them. Empty when no
    // config was found that keyhint knows how to add to.
    QString file;
    bool changed = false;
    // What to tell the person, a line each.
    QStringList lines;
};

// `configHome` is ~/.config; `program` is how the bindings name keyhint;
// `sway` says the running compositor is sway. The file is copied aside
// before it is touched, and one that names keyhint already is left alone.
SetupResult setUpBindings(const QString &configHome, const QString &program, bool sway);

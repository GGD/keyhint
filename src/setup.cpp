#include "setup.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace {

struct Binding {
    const char *mods, *key, *name, *mode;
};
const Binding kBindings[] = {
    {"SUPER", "SEMICOLON", "Keyhint", "hint"},
    {"SUPER SHIFT", "SEMICOLON", "Keyhint grid", "grid"},
    {"SUPER", "APOSTROPHE", "Keyhint scroll", "scroll"},
};

enum Kind { OmarchyLua, HyprlandDescribed, Hyprland, Sway };

QString linesFor(Kind kind, const QString &program) {
    QString text;
    for (const Binding &binding : kBindings) {
        const QString mods = QString::fromLatin1(binding.mods), key = QString::fromLatin1(binding.key);
        const QString run = program + ' ' + binding.mode;
        switch (kind) {
        case OmarchyLua:
            text += QString("o.bind(\"%1 + %2\", \"%3\", \"%4\")\n")
                        .arg(QString(mods).replace(' ', " + "), key, binding.name, run);
            break;
        case HyprlandDescribed:
            text += QString("bindd = %1, %2, %3, exec, %4\n").arg(mods, key.toLower(), binding.name, run);
            break;
        case Hyprland:
            text += QString("bind = %1, %2, exec, %3\n").arg(mods, key.toLower(), run);
            break;
        case Sway:
            text += QString("bindsym %1+%2 exec %3\n")
                        .arg(QString(mods).replace("SUPER", "$mod").replace(" SHIFT", "+Shift"), key.toLower(), run);
            break;
        }
    }
    return text;
}

}

SetupResult setUpBindings(const QString &configHome, const QString &program, bool sway) {
    // Omarchy keeps a person's own bindings in a file of their own, in Lua
    // where Hyprland is configured in Lua and in the older format before.
    const QString hypr = configHome + "/hypr/";
    QString file;
    Kind kind = Hyprland;
    if (sway) {
        file = configHome + "/sway/config";
        kind = Sway;
    } else if (QFile::exists(hypr + "hyprland.lua") && QFile::exists(hypr + "bindings.lua")) {
        file = hypr + "bindings.lua";
        kind = OmarchyLua;
    } else if (QFile::exists(hypr + "bindings.conf")) {
        file = hypr + "bindings.conf";
        kind = HyprlandDescribed;
    } else {
        file = hypr + "hyprland.conf";
    }

    SetupResult result;
    QFile config(file);
    if (!config.open(QIODevice::ReadOnly)) {
        result.lines << "Found no config to add the bindings to. Add these to your compositor's:" << QString()
                     << linesFor(sway ? Sway : Hyprland, program).trimmed();
        return result;
    }
    const QByteArray before = config.readAll();
    config.close();
    result.file = file;
    if (before.contains("keyhint")) {
        result.lines << QString("%1 already binds keyhint; left as it is.").arg(file);
        return result;
    }

    const QString copy = file + ".bak.keyhint." + QDateTime::currentDateTime().toString("yyyyMMddHHmmss");
    if (!QFile::copy(file, copy)) {
        result.lines << QString("Could not copy %1 aside, so it was not changed.").arg(file);
        return result;
    }
    const QString comment = kind == OmarchyLua ? "--" : "#";
    QByteArray after = before;
    if (!after.isEmpty() && !after.endsWith('\n'))
        after += '\n';
    after += QString("\n%1 Keyhint: click and scroll the focused window from the keyboard.\n").arg(comment).toUtf8();
    after += linesFor(kind, program).toUtf8();
    QSaveFile out(file);
    out.setDirectWriteFallback(false);
    if (!out.open(QIODevice::WriteOnly) || out.write(after) != after.size() || !out.commit()) {
        result.lines << QString("Could not write %1.").arg(file);
        return result;
    }
    result.changed = true;
    result.lines << QString("Added to %1 (the file as it was: %2):").arg(file, QFileInfo(copy).fileName()) << QString()
                 << linesFor(kind, program).trimmed() << QString()
                 << (sway ? "Reload sway ($mod+Shift+c) for them to take effect."
                          : "Hyprland picks them up by itself. Press Super + ; to try.");
    return result;
}

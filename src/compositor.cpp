#include "compositor.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>

namespace {

// One request on Hyprland's command socket, which answers and hangs up.
QByteArray askHyprland(const QByteArray &request) {
    const QString path = qEnvironmentVariable("XDG_RUNTIME_DIR") + "/hypr/"
                         + qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE") + "/.socket.sock";
    QLocalSocket socket;
    socket.connectToServer(path);
    if (!socket.waitForConnected(500))
        return {};
    socket.write(request);
    QByteArray answer;
    while (socket.waitForReadyRead(500))
        answer += socket.readAll();
    return answer + socket.readAll();
}

QJsonObject focusedNode(const QJsonObject &node) {
    // Only a window has a pid; a focused empty workspace is not one.
    if (node.value("focused").toBool() && node.contains("pid"))
        return node;
    for (const char *kind : {"nodes", "floating_nodes"}) {
        const QJsonArray children = node.value(QLatin1String(kind)).toArray();
        for (const QJsonValue &child : children) {
            const QJsonObject found = focusedNode(child.toObject());
            if (!found.isEmpty())
                return found;
        }
    }
    return {};
}

} // namespace

FocusedWindow parseHyprlandWindow(const QByteArray &activeWindowJson, const QByteArray &cursorJson) {
    FocusedWindow window;
    const QJsonObject object = QJsonDocument::fromJson(activeWindowJson).object();
    const QJsonArray at = object.value("at").toArray();
    const QJsonArray size = object.value("size").toArray();
    if (at.size() == 2 && size.size() == 2 && object.value("mapped").toBool(true)) {
        window.valid = true;
        window.pid = object.value("pid").toInteger();
        window.title = object.value("title").toString();
        window.geometry = QRect(at[0].toInt(), at[1].toInt(), size[0].toInt(), size[1].toInt());
    }
    const QJsonObject cursor = QJsonDocument::fromJson(cursorJson).object();
    if (cursor.contains("x") && cursor.contains("y")) {
        window.cursorKnown = true;
        window.cursor = QPoint(cursor.value("x").toInt(), cursor.value("y").toInt());
    }
    return window;
}

FocusedWindow parseSwayTree(const QByteArray &treeJson) {
    FocusedWindow window;
    const QJsonObject node = focusedNode(QJsonDocument::fromJson(treeJson).object());
    if (node.isEmpty())
        return window;
    const QJsonObject rect = node.value("rect").toObject();
    window.valid = true;
    window.pid = node.value("pid").toInteger();
    window.title = node.value("name").toString();
    window.geometry = QRect(rect.value("x").toInt(), rect.value("y").toInt(), rect.value("width").toInt(),
                            rect.value("height").toInt());
    return window;
}

FocusedWindow focusedWindow(const QString &address) {
    if (qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE") && !address.isEmpty()) {
        const QJsonArray clients = QJsonDocument::fromJson(askHyprland("j/clients")).array();
        for (const QJsonValue &client : clients)
            if (client.toObject().value("address").toString() == address)
                return parseHyprlandWindow(QJsonDocument(client.toObject()).toJson());
        return {};
    }
    if (qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE"))
        return parseHyprlandWindow(askHyprland("j/activewindow"), askHyprland("j/cursorpos"));

    // sway can't say where the pointer is, so cursorKnown stays false.
    QProcess swaymsg;
    swaymsg.start("swaymsg", {"-t", "get_tree", "-r"});
    if (!swaymsg.waitForFinished(1000))
        return {};
    return parseSwayTree(swaymsg.readAllStandardOutput());
}

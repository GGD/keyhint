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

// The window the keyboard was last in: the end of sway's own record of
// what was focused most recently at each level. While a menu is open the
// keyboard is in the menu, which is no window, and nothing is "focused".
QJsonObject lastFocusedNode(const QJsonObject &node) {
    if (node.contains("pid"))
        return node;
    const QJsonArray order = node.value("focus").toArray();
    if (order.isEmpty())
        return {};
    for (const char *kind : {"nodes", "floating_nodes"}) {
        const QJsonArray children = node.value(QLatin1String(kind)).toArray();
        for (const QJsonValue &child : children)
            if (child.toObject().value("id") == order.first())
                return lastFocusedNode(child.toObject());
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
        window.handle = object.value("stableId").toString();
        window.kind = object.value("class").toString();
        window.geometry = QRect(at[0].toInt(), at[1].toInt(), size[0].toInt(), size[1].toInt());
    }
    const QJsonObject cursor = QJsonDocument::fromJson(cursorJson).object();
    if (cursor.contains("x") && cursor.contains("y")) {
        window.cursorKnown = true;
        window.cursor = QPoint(cursor.value("x").toInt(), cursor.value("y").toInt());
    }
    return window;
}

void parseHyprlandMonitors(FocusedWindow *window, const QByteArray &monitorsJson, const QByteArray &layersJson) {
    QString name;
    const QJsonArray monitors = QJsonDocument::fromJson(monitorsJson).array();
    for (const QJsonValue &value : monitors) {
        const QJsonObject monitor = value.toObject();
        const double scale = qMax(0.1, monitor.value("scale").toDouble(1));
        // A monitor turned on its side swaps its width and height.
        const bool sideways = monitor.value("transform").toInt() % 2 == 1;
        const int width = qRound(monitor.value(sideways ? "height" : "width").toInt() / scale);
        const int height = qRound(monitor.value(sideways ? "width" : "height").toInt() / scale);
        const QRect geometry(monitor.value("x").toInt(), monitor.value("y").toInt(), width, height);
        const bool holdsWindow = window->valid && geometry.contains(window->geometry.center());
        if (holdsWindow || (!window->valid && monitor.value("focused").toBool()) || name.isEmpty()) {
            name = monitor.value("name").toString();
            window->monitor = geometry;
            if (holdsWindow)
                break;
        }
    }

    // Level 2 is "top": bars, docks, and panels, drawn above windows. What
    // covers most of the monitor is a backdrop or a veil, not a bar.
    const QJsonArray top = QJsonDocument::fromJson(layersJson).object().value(name).toObject()
                               .value("levels").toObject().value("2").toArray();
    for (const QJsonValue &value : top) {
        const QJsonObject layer = value.toObject();
        const QRect rect(layer.value("x").toInt(), layer.value("y").toInt(), layer.value("w").toInt(),
                         layer.value("h").toInt());
        const bool veil = qint64(rect.width()) * rect.height() * 2 > qint64(window->monitor.width()) * window->monitor.height();
        if (!rect.isEmpty() && !veil && layer.value("namespace").toString() != "keyhint")
            window->bars << rect;
    }
}

FocusedWindow parseSwayTree(const QByteArray &treeJson) {
    FocusedWindow window;
    const QJsonObject tree = QJsonDocument::fromJson(treeJson).object();
    QJsonObject node = focusedNode(tree);
    if (node.isEmpty())
        node = lastFocusedNode(tree);
    if (node.isEmpty())
        return window;
    const QJsonObject rect = node.value("rect").toObject();
    window.valid = true;
    window.pid = node.value("pid").toInteger();
    window.title = node.value("name").toString();
    window.handle = node.value("foreign_toplevel_identifier").toString();
    window.kind = node.value("app_id").toString();
    window.geometry = QRect(rect.value("x").toInt(), rect.value("y").toInt(), rect.value("width").toInt(),
                            rect.value("height").toInt());
    return window;
}

FocusedWindow focusedWindow(const QString &address) {
    if (qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE") && !address.isEmpty()) {
        const QJsonArray clients = QJsonDocument::fromJson(askHyprland("j/clients")).array();
        for (const QJsonValue &client : clients)
            if (client.toObject().value("address").toString() == address) {
                FocusedWindow window = parseHyprlandWindow(QJsonDocument(client.toObject()).toJson());
                parseHyprlandMonitors(&window, askHyprland("j/monitors"), askHyprland("j/layers"));
                return window;
            }
        return {};
    }
    if (qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE")) {
        FocusedWindow window = parseHyprlandWindow(askHyprland("j/activewindow"), askHyprland("j/cursorpos"));
        parseHyprlandMonitors(&window, askHyprland("j/monitors"), askHyprland("j/layers"));
        return window;
    }

    // sway can't say where the pointer is, so cursorKnown stays false.
    QProcess swaymsg;
    swaymsg.start("swaymsg", {"-t", "get_tree", "-r"});
    if (!swaymsg.waitForFinished(1000))
        return {};
    return parseSwayTree(swaymsg.readAllStandardOutput());
}

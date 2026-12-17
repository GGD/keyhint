import QtQuick
import QtQuick.Window

// The overlay: one transparent surface over the screen, with a label on
// everything that can be clicked, or a frame around what is being scrolled.
Window {
    id: win
    width: 960
    height: 680
    visible: false
    title: "Keyhint"
    color: demo ? theme.background : "transparent"
    // Clicks and the wheel go through to what is underneath; the keyboard
    // is the overlay's by its layer.
    flags: Qt.FramelessWindowHint | Qt.WindowTransparentForInput

    readonly property int labelSize: 13

    // The screen itself, when the hints are drawn on a picture of it.
    Image {
        visible: backdrop !== ""
        source: backdrop
        anchors.fill: parent
    }

    Item {
        id: keys
        objectName: "keys"
        anchors.fill: parent
        focus: true
        Keys.onPressed: (event) => {
            backend.key(event.key, event.text, event.modifiers)
            event.accepted = true
        }
    }

    // Stands in for the applications' own controls when there is no desktop
    // behind the overlay.
    Repeater {
        model: demo && !backend.grid ? backend.hints : []
        delegate: Rectangle {
            required property var modelData
            x: modelData.x
            y: modelData.y
            width: modelData.width
            height: modelData.height
            radius: theme.radius
            color: "transparent"
            border.color: theme.colors.selection
        }
    }

    // Scroll mode marks the window the wheel is turning.
    Rectangle {
        objectName: "scrollFrame"
        visible: backend.mode === "scroll" && backend.problem === ""
        x: backend.window.x
        y: backend.window.y
        width: backend.window.width
        height: backend.window.height
        radius: theme.radius
        color: "transparent"
        border.color: theme.accent
        border.width: 3
    }

    Repeater {
        id: hints
        objectName: "hints"
        model: backend.hints
        delegate: Item {
            id: hint
            required property var modelData
            readonly property string label: modelData.label
            readonly property bool matches: label.startsWith(backend.typed)

            objectName: "hint"
            visible: matches
            x: modelData.x
            y: modelData.y
            width: modelData.width
            height: modelData.height

            // A grid cell shows its edges, so it is clear what a label
            // covers; so does each hint still in the running once typing
            // has begun, when there are few enough to take in.
            Rectangle {
                objectName: "outline"
                visible: backend.grid || backend.typed !== ""
                anchors.fill: parent
                anchors.margins: backend.grid ? 0 : -2
                radius: backend.grid ? 0 : Math.min(4, theme.radius)
                color: "transparent"
                border.color: Qt.alpha(theme.accent, backend.grid ? 0.45 : 0.9)
            }

            Rectangle {
                id: tag
                objectName: "tag"
                // Placed by the backend, which keeps tags off each other.
                x: hint.modelData.tagX - hint.x
                y: hint.modelData.tagY - hint.y
                width: hint.modelData.tagWidth
                height: hint.modelData.tagHeight
                radius: Math.min(4, theme.radius)
                color: theme.accent
                border.color: Qt.rgba(0, 0, 0, 0.35)
                // A grid's labels sit on the very thing being aimed at.
                opacity: backend.grid ? 0.85 : 1

                Text {
                    id: caption
                    anchors.centerIn: parent
                    textFormat: Text.StyledText
                    font.family: "monospace"
                    font.pixelSize: win.labelSize
                    font.bold: true
                    font.capitalization: Font.AllUppercase
                    color: theme.accentForeground
                    // What has been typed fades, so the keys still to press stand out.
                    text: "<font color=\"" + Qt.tint(theme.accent, Qt.alpha(theme.accentForeground, 0.35)) + "\">"
                          + hint.label.substring(0, backend.typed.length) + "</font>"
                          + hint.label.substring(backend.typed.length)
                }
            }
        }
    }

    Rectangle {
        objectName: "problem"
        visible: backend.problem !== ""
        anchors.centerIn: parent
        width: problemText.implicitWidth + 48
        height: problemText.implicitHeight + 32
        radius: theme.radius
        color: theme.background
        border.color: theme.colors.selection

        Text {
            id: problemText
            anchors.centerIn: parent
            color: theme.foreground
            font.pixelSize: 16
            text: backend.problem === "no-window" ? qsTr("No window has the keyboard")
                : backend.problem === "no-targets" ? qsTr("This window doesn't say what can be clicked")
                : backend.problem === "no-pointer" ? qsTr("This compositor doesn't let keyhint move the pointer")
                : ""
        }
    }
}

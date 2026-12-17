#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "setup.h"
#include "accessible.h"
#include "backend.h"
#include "compositor.h"
#include "labels.h"
#include "theme.h"
#include "translator.h"
#include "reading.h"
#include "visual.h"

#include <QPainter>

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

// Every item named `name` under `from`, by the visual tree: a Repeater's
// delegates are its parent's visual children, not its QObject children.
void collect(QQuickItem *from, const QString &name, QList<QQuickItem *> *found) {
    for (QQuickItem *child : from->childItems()) {
        if (child->objectName() == name)
            *found << child;
        collect(child, name, found);
    }
}

QList<QQuickItem *> items(QQuickItem *from, const QString &name) {
    QList<QQuickItem *> found;
    collect(from, name, &found);
    return found;
}

// A scan that answers at once with what the test gave it.
class FakeScanner : public Scanner {
public:
    ScanResult result;
    bool askedForTargets = false;
    void start(bool wantTargets) override {
        askedForTargets = wantTargets;
        emit finished(result);
    }
};

// A pointer that writes down what it was asked to do.
class FakePointer : public Pointer {
public:
    bool present = true;
    QStringList log;
    bool available() override { return present; }
    void moveTo(const QPoint &p) override { log << QString("move %1,%2").arg(p.x()).arg(p.y()); }
    void click(const QPoint &p, Button button, int times) override {
        log << QString("click %1,%2 button %3 x%4").arg(p.x()).arg(p.y()).arg(int(button)).arg(times);
    }
    void scroll(int horizontal, int vertical) override { log << QString("scroll %1,%2").arg(horizontal).arg(vertical); }
};

ScanResult windowWith(const QList<QRect> &targets) {
    ScanResult result;
    result.window = QRect(100, 50, 800, 600);
    result.targets = targets;
    return result;
}

} // namespace

class KeyhintTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void labelsAreShortAndNeverPrefixes() {
        QCOMPARE(hintLabels(0), QStringList());
        QCOMPARE(hintLabels(3, "ab").size(), 3);
        for (int count : {1, 5, 26, 27, 40, 196, 700}) {
            const QStringList labels = hintLabels(count);
            QCOMPARE(labels.size(), count);
            QCOMPARE(QSet<QString>(labels.begin(), labels.end()).size(), count);
            for (const QString &a : labels)
                for (const QString &b : labels)
                    QVERIFY2(a == b || !b.startsWith(a), qPrintable(a + " starts " + b));
        }
        // Up to one key each while they last, and the short ones first.
        QCOMPARE(hintLabels(26).last().size(), 1);
        const QStringList mixed = hintLabels(40);
        QCOMPARE(mixed.first().size(), 1);
        QCOMPARE(mixed.last().size(), 2);
    }

    void hyprlandWindowIsParsed() {
        const FocusedWindow window = parseHyprlandWindow(
            R"({"mapped": true, "at": [12, 42], "size": [2536, 1386], "pid": 4242, "title": "Notes"})",
            R"({"x": 147, "y": 848})");
        QVERIFY(window.valid);
        QCOMPARE(window.pid, 4242);
        QCOMPARE(window.title, QString("Notes"));
        QCOMPARE(window.geometry, QRect(12, 42, 2536, 1386));
        QVERIFY(window.cursorKnown);
        QCOMPARE(window.cursor, QPoint(147, 848));
        // An empty workspace answers with an empty object.
        QVERIFY(!parseHyprlandWindow("{}").valid);
        QVERIFY(!parseHyprlandWindow("").valid);
    }

    void swayTreeIsSearchedForTheFocusedWindow() {
        const FocusedWindow window = parseSwayTree(R"({"nodes": [{"nodes": [
            {"pid": 1, "name": "other", "focused": false, "rect": {"x": 0, "y": 0, "width": 10, "height": 10}}],
            "floating_nodes": [
            {"pid": 7, "name": "floater", "focused": true, "rect": {"x": 30, "y": 40, "width": 500, "height": 300}}]}]})");
        QVERIFY(window.valid);
        QCOMPARE(window.pid, 7);
        QCOMPARE(window.geometry, QRect(30, 40, 500, 300));
        QVERIFY(!window.cursorKnown);
        // A focused workspace with nothing in it is not a window.
        QVERIFY(!parseSwayTree(R"({"nodes": [{"focused": true, "name": "1"}]})").valid);
    }

    void hyprlandMonitorsAndBarsAreParsed() {
        FocusedWindow window = parseHyprlandWindow(R"({"mapped": true, "at": [2600, 42], "size": [800, 600], "pid": 1, "title": "x"})");
        parseHyprlandMonitors(&window,
            R"([{"name": "A", "x": 0, "y": 0, "width": 2560, "height": 1440, "scale": 1, "transform": 0, "focused": true},
                {"name": "B", "x": 2560, "y": 0, "width": 3840, "height": 2160, "scale": 2, "transform": 0, "focused": false}])",
            R"({"B": {"levels": {"0": [{"x": 2560, "y": 0, "w": 1920, "h": 1080, "namespace": "wallpaper"}],
                                  "2": [{"x": 2560, "y": 0, "w": 1920, "h": 30, "namespace": "bar"},
                                        {"x": 2560, "y": 0, "w": 1920, "h": 1080, "namespace": "veil"}]}}})");
        // The monitor the window is on, in layout units, with its bar and
        // not what covers the whole of it.
        QCOMPARE(window.monitor, QRect(2560, 0, 1920, 1080));
        QCOMPARE(window.bars, QList<QRect>{QRect(2560, 0, 1920, 30)});

        // With no window, the focused monitor.
        FocusedWindow none;
        parseHyprlandMonitors(&none, R"([{"name": "A", "x": 0, "y": 0, "width": 2560, "height": 1440, "scale": 1, "focused": false},
                                         {"name": "B", "x": 2560, "y": 0, "width": 1920, "height": 1080, "scale": 1, "focused": true}])", "{}");
        QCOMPARE(none.monitor, QRect(2560, 0, 1920, 1080));
    }

    void textAndIconsAreSeenAndFramesAreNot() {
        QImage image(600, 200, QImage::Format_RGB32);
        image.fill(QColor("#202428"));
        QPainter painter(&image);
        // A bordered panel holding two labels far apart and an icon.
        painter.setPen(QColor("#8090a0"));
        painter.drawRect(10, 10, 580, 180);
        QFont font;
        font.setPixelSize(16);
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.drawText(QPoint(40, 60), "Open file");
        painter.drawText(QPoint(300, 60), "Settings");
        painter.fillRect(QRect(500, 120, 18, 18), Qt::white);
        painter.end();

        const QList<QRect> found = tidyTargets(detectTargets(image));
        QCOMPARE(found.size(), 3);
        // The words of a label are one target; the panel's frame is none.
        QVERIFY(found[0].left() >= 36 && found[0].right() <= 130 && found[0].width() > 40);
        QVERIFY(found[1].left() >= 296 && found[1].width() > 40);
        QVERIFY(found[2].intersects(QRect(500, 120, 18, 18)) && found[2].width() < 30);
    }

    void linksInASentenceAreSeen() {
        QImage image(900, 120, QImage::Format_RGB32);
        image.fill(QColor("#ffffff"));
        QPainter painter(&image);
        QFont font;
        font.setPixelSize(16);
        painter.setFont(font);
        const QFontMetrics metrics(font);
        // A long sentence with two links in it, and a plain one below.
        int x = 20;
        QList<QRect> drawn;
        const QList<QPair<QString, bool>> words{{"Read the ", false}, {"installation guide", true},
            {" before you start, or ask in the ", false}, {"forum", true}, {" when something is unclear to you.", false}};
        for (const auto &[text, link] : words) {
            painter.setPen(link ? QColor("#0b57d0") : QColor("#202020"));
            painter.drawText(QPoint(x, 40), text);
            if (link)
                drawn << QRect(x, 24, metrics.horizontalAdvance(text), 22);
            x += metrics.horizontalAdvance(text);
        }
        painter.setPen(QColor("#202020"));
        painter.drawText(QPoint(20, 90), "Nothing on this second line of the paragraph can be clicked, however long it runs on.");
        painter.end();

        const QList<QRect> found = tidyTargets(detectTargets(image));
        // The two links, and none of the words around them.
        QCOMPARE(found.size(), 2);
        for (int i = 0; i < 2; ++i) {
            QVERIFY2(drawn[i].adjusted(-3, -3, 3, 3).contains(found[i]), "a link's box strays off the link");
            QVERIFY(found[i].width() > drawn[i].width() * 0.8);
        }
    }

    void thingsGrownTogetherComeApart() {
        // A chat message: a picture, a name beside it, a link under the name.
        QImage image(600, 120, QImage::Format_RGB32);
        image.fill(QColor("#1a1d21"));
        QPainter painter(&image);
        painter.fillRect(QRect(20, 30, 40, 40), QColor("#e8a33d"));
        painter.fillRect(QRect(30, 40, 12, 12), QColor("#202020"));
        QFont font;
        font.setPixelSize(15);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(QColor("#f0f0f0"));
        painter.drawText(QPoint(72, 45), "Somebody");
        font.setBold(false);
        painter.setFont(font);
        painter.setPen(QColor("#1d9bd1"));
        painter.drawText(QPoint(72, 66), "app.example.com/developers/console");
        const int linkWidth = QFontMetrics(font).horizontalAdvance("app.example.com/developers/console");
        painter.end();

        const QList<QRect> found = detectTargets(image);
        const QRect link(72, 50, linkWidth, 22);
        QVERIFY2(std::any_of(found.cbegin(), found.cend(), [&](const QRect &rect) {
            return link.adjusted(-3, -3, 3, 3).contains(rect) && rect.width() > linkWidth * 0.8;
        }), "the link under the name has no target of its own");
        QVERIFY(found.size() >= 3);
    }

    void aViewAdriftIsPlacedByWhatIsSeen() {
        // A page's controls from its own corner on, and what is seen of
        // them in a window whose toolbar and sidebar push the page aside.
        const QPoint where(212, 54);
        QList<QRect> controls, seen;
        for (int i = 0; i < 8; ++i) {
            const QRect box(40, 100 + i * 44, 20, 20), link(80, 98 + i * 44, 120 + i * 9, 24);
            controls << box << link;
            // Ink is a little smaller than the box it is in.
            seen << box.translated(where).adjusted(1, 1, -1, -1) << link.translated(where).adjusted(0, 5, -2, -6);
        }
        // The window's own things, which match nothing.
        seen << QRect(10, 10, 22, 22) << QRect(60, 12, 300, 18) << QRect(8, 200, 150, 30);
        QPoint shift;
        QVERIFY(placeAdrift(controls, seen, QSize(1400, 900), QSize(1180, 840), &shift));
        QVERIFY2((shift - where).manhattanLength() <= 3, qPrintable(QString("%1,%2").arg(shift.x()).arg(shift.y())));

        // Nothing seen that fits: the view stays unplaced.
        QVERIFY(!placeAdrift(controls, {QRect(10, 10, 22, 22), QRect(500, 500, 300, 300)}, QSize(1400, 900), QSize(1180, 840), &shift));
    }

    void addressesAreFoundAmongWordsRead() {
        const QByteArray tsv =
            "level\tpage_num\tblock_num\tpar_num\tline_num\tword_num\tleft\ttop\twidth\theight\tconf\ttext\n"
            "5\t1\t1\t1\t1\t1\t30\t27\t12\t12\t68\t*\n"
            "5\t1\t1\t1\t1\t2\t100\t20\t470\t21\t54\tFetch(https://github.com/someone/hints)\n"
            "5\t1\t1\t1\t2\t1\t32\t54\t88\t16\t90\tReceived\n"
            "5\t1\t1\t1\t3\t1\t200\t90\t330\t21\t87\twww.example.org/guide/install.html,\n"
            "5\t1\t1\t1\t4\t1\t50\t130\t150\t21\t89\tsrc/main.cpp:42\n"
            "5\t1\t1\t1\t5\t1\t60\t170\t110\t21\t89\texample.com\n";
        const QList<QRect> links = linksAmongWords(tsv);
        QCOMPARE(links.size(), 3);
        // The address alone: not the word before the bracket, not the
        // bracket after, not the comma.
        QCOMPARE(links[0], QRect(172, 20, 386, 21));
        QCOMPARE(links[1], QRect(200, 90, 321, 21));
        QCOMPARE(links[2], QRect(60, 170, 110, 21));
    }

    void aBarAloneCanBeHinted() {
        // No window has the keyboard, but the scan saw the bar.
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result.monitor = QRect(0, 0, 1920, 1080);
        scanner.result.targets = {QRect(10, 5, 20, 20)};
        Backend backend(Backend::Hint, &scanner, &pointer);
        QSignalSpy ready(&backend, &Backend::ready);
        backend.start();
        QCOMPARE(backend.problem(), QString());
        QCOMPARE(ready.first().first().toRect(), QRect(0, 0, 1920, 1080));
        backend.key(Qt::Key_S, "", Qt::NoModifier);
        QCOMPARE(pointer.log, QStringList{"click 19,14 button 0 x1"});

        // Scrolling and the grid need a window.
        Backend scroll(Backend::Scroll, &scanner, &pointer);
        scroll.start();
        QCOMPARE(scroll.problem(), QString("no-window"));
    }

    void targetsAreTidied() {
        // A link and the text in it land on one spot; rows read left to right.
        const QList<QRect> tidy = tidyTargets({QRect(300, 100, 80, 20), QRect(10, 101, 80, 20), QRect(302, 101, 76, 18),
                                               QRect(10, 10, 50, 20)});
        QCOMPARE(tidy, (QList<QRect>{QRect(10, 10, 50, 20), QRect(10, 101, 80, 20), QRect(300, 100, 80, 20)}));
    }

    void typingALabelClicksItsTarget() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({QRect(110, 60, 40, 20), QRect(200, 60, 40, 20)});
        Backend backend(Backend::Hint, &scanner, &pointer);
        QSignalSpy ready(&backend, &Backend::ready), dismiss(&backend, &Backend::dismiss), finished(&backend, &Backend::finished);
        backend.start();
        QVERIFY(scanner.askedForTargets);
        QCOMPARE(ready.count(), 1);
        QCOMPARE(backend.hints().size(), 2);
        QCOMPARE(backend.hints().at(1).toMap().value("label").toString(), QString("a"));

        // A key no label starts with changes nothing.
        backend.key(Qt::Key_Z, "z", Qt::NoModifier);
        QCOMPARE(backend.typed(), QString());
        QVERIFY(pointer.log.isEmpty());

        backend.key(Qt::Key_A, "a", Qt::NoModifier);
        // The overlay goes before the click, or it would be in the way.
        QCOMPARE(dismiss.count(), 1);
        QCOMPARE(pointer.log, QStringList{"click 219,69 button 0 x1"});
        QCOMPARE(finished.count(), 1);
        // And nothing after it counts.
        backend.key(Qt::Key_S, "s", Qt::NoModifier);
        QCOMPARE(pointer.log.size(), 1);
    }

    void modifiersChooseTheClick_data() {
        QTest::addColumn<int>("modifiers");
        QTest::addColumn<QString>("expected");
        QTest::newRow("shift is the right button") << int(Qt::ShiftModifier) << "click 129,69 button 1 x1";
        QTest::newRow("control is the middle button") << int(Qt::ControlModifier) << "click 129,69 button 2 x1";
        QTest::newRow("alt is a double click") << int(Qt::AltModifier) << "click 129,69 button 0 x2";
    }

    void modifiersChooseTheClick() {
        QFETCH(int, modifiers);
        QFETCH(QString, expected);
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({QRect(110, 60, 40, 20)});
        Backend backend(Backend::Hint, &scanner, &pointer);
        backend.start();
        // The modifier going down is not an answer.
        backend.key(Qt::Key_Shift, "", modifiers);
        backend.key(Qt::Key_S, "S", modifiers);
        QCOMPARE(pointer.log, QStringList{expected});
    }

    void longLabelsNarrowAndBackspaceWidens() {
        FakeScanner scanner;
        FakePointer pointer;
        QList<QRect> targets;
        for (int i = 0; i < 40; ++i)
            targets << QRect(110 + i * 15, 60, 10, 20);
        scanner.result = windowWith(targets);
        Backend backend(Backend::Hint, &scanner, &pointer);
        backend.start();
        const QString last = backend.hints().last().toMap().value("label").toString();
        QCOMPARE(last.size(), 2);
        backend.key(Qt::Key_A + (last[0].unicode() - 'a'), "", Qt::NoModifier);
        QCOMPARE(backend.typed(), last.left(1));
        QVERIFY(pointer.log.isEmpty());
        backend.key(Qt::Key_Backspace, "", Qt::NoModifier);
        QCOMPARE(backend.typed(), QString());
        backend.key(Qt::Key_A + (last[0].unicode() - 'a'), "", Qt::NoModifier);
        backend.key(Qt::Key_A + (last[1].unicode() - 'a'), "", Qt::NoModifier);
        QCOMPARE(pointer.log, QStringList{"click 699,69 button 0 x1"});
    }

    void escapeLeavesWithoutClicking() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({QRect(110, 60, 40, 20)});
        Backend backend(Backend::Hint, &scanner, &pointer);
        QSignalSpy finished(&backend, &Backend::finished);
        backend.start();
        backend.key(Qt::Key_Escape, "", Qt::NoModifier);
        QCOMPARE(finished.count(), 1);
        QVERIFY(pointer.log.isEmpty());
    }

    void aSilentWindowSaysSoAndGetsNoGrid() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({});
        Backend backend(Backend::Hint, &scanner, &pointer);
        backend.start();
        // Hints go on real controls only; the grid is asked for by name.
        QVERIFY(!backend.grid());
        QVERIFY(backend.hints().isEmpty());
        QCOMPARE(backend.problem(), QString("no-targets"));
    }

    void theGridReachesAnyPoint() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({});
        Backend backend(Backend::Grid, &scanner, &pointer);
        backend.start();
        QVERIFY(backend.grid());
        QCOMPARE(backend.problem(), QString());
        // 800 by 600 is five cells across and six down, two keys each.
        QCOMPARE(backend.hints().size(), 30);
        QCOMPARE(backend.hints().first().toMap().value("label").toString(), QString("ss"));

        // Row a, column d: the second row's third cell, then its spots.
        backend.key(Qt::Key_A, "", Qt::NoModifier);
        backend.key(Qt::Key_D, "", Qt::NoModifier);
        QVERIFY(pointer.log.isEmpty());
        QCOMPARE(backend.hints().size(), 12);
        QCOMPARE(backend.typed(), QString());
        const QRect cell(420, 150, 160, 100);
        const QVariantMap first = backend.hints().first().toMap();
        QCOMPARE(QPoint(first.value("x").toInt(), first.value("y").toInt()), cell.topLeft());

        // Backspace goes back to the cells, and the cell can be entered again.
        backend.key(Qt::Key_Backspace, "", Qt::NoModifier);
        QCOMPARE(backend.hints().size(), 30);
        backend.key(Qt::Key_A, "", Qt::NoModifier);
        backend.key(Qt::Key_D, "", Qt::NoModifier);
        backend.key(Qt::Key_S, "", Qt::NoModifier);
        QCOMPARE(pointer.log, QStringList{"click 439,166 button 0 x1"});
    }

    void spaceClicksTheMiddleOfACell() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({QRect(110, 60, 40, 20)});
        // Asked for by name, the grid ignores what the window offers.
        Backend backend(Backend::Grid, &scanner, &pointer);
        backend.start();
        QVERIFY(!scanner.askedForTargets);
        QVERIFY(backend.grid());
        backend.key(Qt::Key_S, "", Qt::NoModifier);
        backend.key(Qt::Key_S, "", Qt::NoModifier);
        backend.key(Qt::Key_Space, " ", Qt::ShiftModifier);
        QCOMPARE(pointer.log, QStringList{"click 179,99 button 1 x1"});
    }

    void scrollKeysTurnTheWheel() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({});
        scanner.result.cursorKnown = true;
        scanner.result.cursor = QPoint(5, 5);
        Backend backend(Backend::Scroll, &scanner, &pointer);
        QSignalSpy finished(&backend, &Backend::finished);
        backend.start();
        // The pointer was elsewhere, so it is brought to the window first.
        QCOMPARE(pointer.log, QStringList{"move 499,349"});
        pointer.log.clear();

        backend.key(Qt::Key_J, "j", Qt::NoModifier);
        backend.key(Qt::Key_K, "k", Qt::NoModifier);
        backend.key(Qt::Key_H, "h", Qt::NoModifier);
        backend.key(Qt::Key_L, "l", Qt::NoModifier);
        // Half of 600 pixels is three notches.
        backend.key(Qt::Key_D, "d", Qt::NoModifier);
        backend.key(Qt::Key_U, "u", Qt::NoModifier);
        QCOMPARE(pointer.log, (QStringList{"scroll 0,1", "scroll 0,-1", "scroll -1,0", "scroll 1,0", "scroll 0,3", "scroll 0,-3"}));
        pointer.log.clear();

        backend.key(Qt::Key_G, "G", Qt::ShiftModifier);
        QVERIFY(pointer.log.size() > 50);
        QCOMPARE(pointer.log.first(), QString("scroll 0,6"));
        pointer.log.clear();
        backend.key(Qt::Key_G, "g", Qt::NoModifier);
        QCOMPARE(pointer.log.first(), QString("scroll 0,-6"));

        QCOMPARE(finished.count(), 0);
        backend.key(Qt::Key_Q, "q", Qt::NoModifier);
        QCOMPARE(finished.count(), 1);
    }

    void targetsFoundLaterJoinWithoutChangingLabels() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({QRect(10, 10, 40, 20), QRect(10, 50, 40, 20)});
        scanner.result.toCome = 4;
        Backend backend(Backend::Hint, &scanner, &pointer);
        backend.start();
        const QVariantList before = backend.hints();
        QCOMPARE(before.size(), 2);

        emit scanner.later({QRect(200, 100, 80, 16)});
        const QVariantList after = backend.hints();
        QCOMPARE(after.size(), 3);
        QCOMPARE(after.mid(0, 2), before);
        const QString label = after.last().toMap().value("label").toString();
        for (const QChar &letter : label)
            backend.key(Qt::Key_A + (letter.toUpper().unicode() - 'A'), letter, Qt::NoModifier);
        QCOMPARE(pointer.log.last(), QString("click 239,107 button 0 x1"));
    }

    void aWindowOfNothingButTextWaitsForItsLinks() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({});
        scanner.result.toCome = 4;
        Backend backend(Backend::Hint, &scanner, &pointer);
        QSignalSpy ready(&backend, &Backend::ready);
        backend.start();
        QCOMPARE(backend.problem(), QString());
        QCOMPARE(ready.count(), 0);
        emit scanner.later({});
        QCOMPARE(backend.problem(), QString("no-targets"));
    }

    void aHeldScrollKeyPicksUpSpeed() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({});
        scanner.result.cursorKnown = true;
        scanner.result.cursor = QPoint(300, 300);
        Backend backend(Backend::Scroll, &scanner, &pointer);
        backend.start();
        for (int i = 0; i < 40; ++i)
            backend.key(Qt::Key_J, "j", Qt::NoModifier);
        QCOMPARE(pointer.log.first(), QString("scroll 0,1"));
        QCOMPARE(pointer.log.at(8), QString("scroll 0,2"));
        // And no faster than four notches at a time.
        QCOMPARE(pointer.log.last(), QString("scroll 0,4"));
        // Another key starts over.
        backend.key(Qt::Key_K, "k", Qt::NoModifier);
        QCOMPARE(pointer.log.last(), QString("scroll 0,-1"));
    }

    void scrollLeavesAPointerThatIsAlreadyThere() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({});
        scanner.result.cursorKnown = true;
        scanner.result.cursor = QPoint(300, 300);
        Backend backend(Backend::Scroll, &scanner, &pointer);
        backend.start();
        QVERIFY(pointer.log.isEmpty());
    }

    void problemsAreSaidAndEndOnAnyKey() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result.problem = ScanResult::NoWindow;
        Backend none(Backend::Hint, &scanner, &pointer);
        QSignalSpy ready(&none, &Backend::ready), finished(&none, &Backend::finished);
        none.start();
        QCOMPARE(none.problem(), QString("no-window"));
        // Shown, so it can be read.
        QCOMPARE(ready.count(), 1);
        none.key(Qt::Key_J, "j", Qt::NoModifier);
        QCOMPARE(finished.count(), 1);

        scanner.result = windowWith({QRect(110, 60, 40, 20)});
        pointer.present = false;
        Backend noPointer(Backend::Hint, &scanner, &pointer);
        noPointer.start();
        QCOMPARE(noPointer.problem(), QString("no-pointer"));
        QVERIFY(noPointer.hints().isEmpty());
    }

    void hintsAreToldInTheScreensCoordinates() {
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({QRect(2000, 60, 40, 20)});
        scanner.result.window = QRect(1920, 0, 800, 600);
        Backend backend(Backend::Hint, &scanner, &pointer);
        backend.start();
        backend.setScreen(QRect(1920, 0, 2560, 1440));
        QCOMPARE(backend.hints().first().toMap().value("x").toInt(), 80);
        QCOMPARE(backend.window(), QRect(0, 0, 800, 600));
        // The click is still where the compositor has it.
        backend.key(Qt::Key_S, "s", Qt::NoModifier);
        QCOMPARE(pointer.log, QStringList{"click 2019,69 button 0 x1"});
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowShowsHintsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakeScanner scanner;
        FakePointer pointer;
        QList<QRect> targets;
        for (int i = 0; i < 40; ++i)
            targets << QRect(110 + i * 15, 60, 10, 20);
        // One at the very corner of the screen: its label must stay on it.
        targets << QRect(0, 0, 6, 6);
        scanner.result = windowWith(targets);
        Backend backend(Backend::Hint, &scanner, &pointer);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("demo", false);
        engine.rootContext()->setContextProperty("backdrop", QString());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        // Nothing shows until the scan is in.
        QVERIFY(!window->isVisible());
        connect(&backend, &Backend::ready, window, [&] {
            backend.setScreen(QRect(0, 0, window->width(), window->height()));
            window->show();
        });
        backend.start();
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        const auto shown = [&] {
            QStringList labels;
            for (QQuickItem *hint : items(window->contentItem(), "hint"))
                if (hint->isVisible())
                    labels << hint->property("label").toString();
            return labels;
        };
        QCOMPARE(shown().size(), 41);
        for (QQuickItem *tag : items(window->contentItem(), "tag")) {
            const QRectF onScreen = tag->mapRectToScene(tag->boundingRect());
            QVERIFY2(QRectF(0, 0, window->width(), window->height()).contains(onScreen), "a label is off the screen");
        }
        // Forty targets fifteen pixels apart: their tags still keep clear
        // of each other.
        const QList<QQuickItem *> tags = items(window->contentItem(), "tag");
        for (int i = 0; i < tags.size(); ++i)
            for (int j = i + 1; j < tags.size(); ++j)
                QVERIFY2(!tags[i]->mapRectToScene(tags[i]->boundingRect())
                              .intersects(tags[j]->mapRectToScene(tags[j]->boundingRect())),
                         "two labels overlap");

        // The first key of a two-key label leaves only the labels it starts.
        const QString last = backend.hints().at(39).toMap().value("label").toString();
        QCOMPARE(last.size(), 2);
        QTest::keyClick(window, last[0].toLatin1());
        QCOMPARE(backend.typed(), last.left(1));
        QVERIFY(shown().size() < 41);
        for (const QString &label : shown())
            QVERIFY(label.startsWith(last[0]));
        QTest::keyClick(window, Qt::Key_Backspace);
        QCOMPARE(shown().size(), 41);

        // Shift and a one-key label: the right button, on the target's middle.
        const QString first = backend.hints().first().toMap().value("label").toString();
        QCOMPARE(first.size(), 1);
        QTest::keyClick(window, Qt::Key(Qt::Key_A + (first[0].unicode() - 'a')), Qt::ShiftModifier);
        QCOMPARE(pointer.log, QStringList{"click 114,69 button 1 x1"});

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void windowFramesWhatIsScrolledAndSaysProblems() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakeScanner scanner;
        FakePointer pointer;
        scanner.result = windowWith({});

        const auto load = [&](QQmlApplicationEngine &engine, Backend &backend, QStringList &warnings) {
            connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
                for (const auto &error : errors)
                    warnings << error.toString();
            });
            engine.rootContext()->setContextProperty("translator", &translator);
            engine.rootContext()->setContextProperty("theme", &theme);
            engine.rootContext()->setContextProperty("backend", &backend);
            engine.rootContext()->setContextProperty("demo", false);
        engine.rootContext()->setContextProperty("backdrop", QString());
            engine.load(QUrl("qrc:/Main.qml"));
            auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
            if (window) {
                backend.start();
                window->show();
            }
            return window;
        };
        QStringList warnings;
        {
            Backend backend(Backend::Scroll, &scanner, &pointer);
            QQmlApplicationEngine engine;
            auto *window = load(engine, backend, warnings);
            QVERIFY(window && QTest::qWaitForWindowExposed(window));
            auto *frame = item(window->contentItem(), "scrollFrame");
            QVERIFY(frame && frame->isVisible());
            QCOMPARE(QRectF(frame->x(), frame->y(), frame->width(), frame->height()), QRectF(100, 50, 800, 600));
            QVERIFY(!item(window->contentItem(), "problem")->isVisible());
            window->requestActivate();
            QVERIFY(QTest::qWaitForWindowActive(window));
            pointer.log.clear();
            QTest::keyClick(window, Qt::Key_J);
            QCOMPARE(pointer.log, QStringList{"scroll 0,1"});
        }
        {
            scanner.result.problem = ScanResult::NoWindow;
            Backend backend(Backend::Scroll, &scanner, &pointer);
            QQmlApplicationEngine engine;
            auto *window = load(engine, backend, warnings);
            QVERIFY(window && QTest::qWaitForWindowExposed(window));
            QVERIFY(item(window->contentItem(), "problem")->isVisible());
            QVERIFY(!item(window->contentItem(), "scrollFrame")->isVisible());
        }
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void setupAddsTheBindingsOnceAndKeepsACopy() {
        QTemporaryDir home;
        QVERIFY(QDir(home.path()).mkpath("hypr"));
        const auto write = [&](const QString &name, const QByteArray &text) {
            QFile file(home.path() + "/hypr/" + name);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text);
        };
        const auto read = [&](const QString &name) {
            QFile file(home.path() + "/hypr/" + name);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };

        // Nothing to add to: say what to add, and touch nothing.
        SetupResult result = setUpBindings(home.path(), "keyhint", false);
        QVERIFY(result.file.isEmpty());
        QVERIFY(result.lines.join('\n').contains("bind = SUPER, semicolon, exec, keyhint hint"));

        // Omarchy's Lua config, with no newline at its end.
        write("hyprland.lua", "require(\"bindings\")\n");
        write("bindings.lua", "-- mine");
        write("bindings.conf", "# old\n");
        result = setUpBindings(home.path(), "/home/me/.local/bin/keyhint", false);
        QVERIFY(result.changed);
        QVERIFY(result.file.endsWith("bindings.lua"));
        const QByteArray lua = read("bindings.lua");
        QVERIFY(lua.startsWith("-- mine\n"));
        QVERIFY(lua.contains("o.bind(\"SUPER + SEMICOLON\", \"Keyhint\", \"/home/me/.local/bin/keyhint hint\")"));
        QVERIFY(lua.contains("o.bind(\"SUPER + SHIFT + SEMICOLON\", \"Keyhint grid\", \"/home/me/.local/bin/keyhint grid\")"));
        QCOMPARE(read("bindings.conf"), QByteArray("# old\n"));
        const QStringList copies = QDir(home.path() + "/hypr").entryList({"bindings.lua.bak.keyhint.*"});
        QCOMPARE(copies.size(), 1);
        QCOMPARE(read(copies.first()), QByteArray("-- mine"));

        // A second time changes nothing.
        result = setUpBindings(home.path(), "keyhint", false);
        QVERIFY(!result.changed);
        QCOMPARE(read("bindings.lua"), lua);

        // sway has a config of its own.
        QVERIFY(QDir(home.path()).mkpath("sway"));
        QFile sway(home.path() + "/sway/config");
        QVERIFY(sway.open(QIODevice::WriteOnly));
        sway.write("set $mod Mod4\n");
        sway.close();
        result = setUpBindings(home.path(), "keyhint", true);
        QVERIFY(result.changed);
        QVERIFY(sway.open(QIODevice::ReadOnly));
        QVERIFY(sway.readAll().contains("bindsym $mod+Shift+semicolon exec keyhint grid"));
    }
};

QTEST_MAIN(KeyhintTests)
#include "keyhint_tests.moc"

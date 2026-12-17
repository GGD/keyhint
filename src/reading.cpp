#include "reading.h"

#include <QDir>
#include <QElapsedTimer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QThread>

#include <memory>
#include <vector>

namespace {

// Hints that come late are worse than hints without written links, so the
// reading gets this long and is split over this many readers at most.
constexpr int kPatienceMs = 700, kMostReaders = 12;

} // namespace

QList<QRect> linksAmongWords(const QByteArray &tsv) {
    static const QRegularExpression address(
        "(?:https?://|www\\.)[^\\s<>\"']+|\\b[\\w-]+(?:\\.[\\w-]+)*\\.(?:com|org|net|io|dev|ai|app)\\b(?:/[^\\s<>\"']*)?",
        QRegularExpression::CaseInsensitiveOption);
    QList<QRect> links;
    for (const QByteArray &row : tsv.split('\n')) {
        // level, page, block, paragraph, line, word, left, top, width, height, confidence, text
        const QList<QByteArray> cell = row.split('\t');
        if (cell.size() < 12)
            continue;
        const QString word = QString::fromUtf8(cell[11]);
        const QRect box(cell[6].toInt(), cell[7].toInt(), cell[8].toInt(), cell[9].toInt());
        const auto match = address.match(word);
        if (!match.hasMatch() || box.isEmpty())
            continue;
        qsizetype start = match.capturedStart(), length = match.capturedLength();
        // What follows an address in a sentence is not part of it, nor is
        // the bracket that closes one opened before it.
        while (length > 1 && QString(".,;:!?'\"]>").contains(word[start + length - 1]))
            --length;
        const QStringView found = QStringView(word).mid(start, length);
        if (found.endsWith(u')') && found.count(u'(') < found.count(u')'))
            --length;
        // tesseract boxes whole words; the letters are near enough the
        // same width to find the address's share of the box.
        const double each = double(box.width()) / word.size();
        links << QRect(box.x() + qRound(start * each), box.y(), qRound(length * each), box.height());
    }
    return links;
}

QList<QRect> writtenLinks(const QImage &image, const QList<QRect> &sentences) {
    if (sentences.isEmpty() || QStandardPaths::findExecutable("tesseract").isEmpty())
        return {};

    // Rows of text, top to bottom, each a strip as wide as its sentences.
    QList<QRect> rows = sentences;
    std::sort(rows.begin(), rows.end(), [](const QRect &a, const QRect &b) { return a.y() < b.y(); });
    QList<QRect> strips;
    qint64 area = 0;
    for (const QRect &row : std::as_const(rows)) {
        if (!strips.isEmpty() && row.y() <= strips.last().bottom())
            strips.last() |= row;
        else
            strips << row;
    }
    for (QRect &strip : strips) {
        strip = strip.adjusted(-6, -4, 6, 4).intersected(image.rect());
        area += qint64(strip.width()) * strip.height();
    }

    // One reader a share of the text, each with one thread: many small
    // readers finish sooner than one that threads itself.
    const int readers = qBound(1, QThread::idealThreadCount(), kMostReaders);
    QList<QRect> shares;
    qint64 held = 0;
    for (const QRect &strip : std::as_const(strips)) {
        if (shares.isEmpty() || (held >= area / readers && shares.size() < readers)) {
            shares << strip;
            held = 0;
        } else {
            shares.last() |= strip;
        }
        held += qint64(strip.width()) * strip.height();
    }

    QProcessEnvironment quiet = QProcessEnvironment::systemEnvironment();
    quiet.insert("OMP_THREAD_LIMIT", "1");
    const QDir folder(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation));
    std::vector<std::unique_ptr<QTemporaryFile>> pictures;
    std::vector<std::unique_ptr<QProcess>> reading;
    for (const QRect &share : std::as_const(shares)) {
        // Each reader gets its share as a file: through a pipe the
        // pictures would go out one after another, not side by side.
        auto &file = pictures.emplace_back(std::make_unique<QTemporaryFile>(folder.filePath("keyhint-XXXXXX.pgm")));
        if (!file->open() || !image.copy(share).convertToFormat(QImage::Format_Grayscale8).save(file.get(), "PGM"))
            return {};
        file->close();
        auto &reader = reading.emplace_back(std::make_unique<QProcess>());
        reader->setProcessEnvironment(quiet);
        reader->setStandardErrorFile(QProcess::nullDevice());
        reader->start("tesseract", {file->fileName(), "-", "--psm", "6", "-l", "eng", "tsv"});
    }

    QList<QRect> links;
    QElapsedTimer waited;
    waited.start();
    for (size_t i = 0; i < reading.size(); ++i) {
        QProcess &reader = *reading[i];
        if (!reader.waitForFinished(qMax(1, kPatienceMs - int(waited.elapsed())))) {
            reader.kill();
            reader.waitForFinished(200);
            continue;
        }
        for (const QRect &link : linksAmongWords(reader.readAllStandardOutput()))
            links << link.translated(shares[qsizetype(i)].topLeft());
    }
    return links;
}

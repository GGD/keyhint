#pragma once

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QRect>

// Links that look like any other word can only be found by reading: an
// address written out in a terminal, a chat, a log. tesseract does the
// reading where it is installed, and only over `sentences`, the lines of
// running text in `image`; without it nothing is found. Rectangles are in
// the image's pixels.
QList<QRect> writtenLinks(const QImage &image, const QList<QRect> &sentences);

// The addresses among the words tesseract reports (its TSV output), each
// cut down to the address itself: "Fetch(https://a.example/b)" gives the
// part between the brackets.
QList<QRect> linksAmongWords(const QByteArray &tsv);

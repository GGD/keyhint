#include "labels.h"

#include <algorithm>

QStringList hintLabels(int count, const QString &alphabet) {
    if (count <= 0 || alphabet.isEmpty())
        return {};
    if (alphabet.size() == 1) {
        // One key can't make a prefix-free set of more than one label.
        return {alphabet};
    }

    // Grow a tree breadth first: each pass turns the oldest label into one
    // longer label per key. The labels not yet expanded are the leaves, and
    // leaves are never prefixes of each other.
    QStringList labels{QString()};
    int offset = 0;
    while (labels.size() - offset < count || labels.size() == 1) {
        const QString label = labels.at(offset++);
        for (const QChar key : alphabet)
            labels << key + label;
    }
    labels = labels.mid(offset, count);

    // Built back to front, so reversing puts the varying key last and
    // neighbours share their first key. The short labels come first: they
    // go to what is nearest the top of the window.
    for (QString &label : labels)
        std::reverse(label.begin(), label.end());
    std::stable_sort(labels.begin(), labels.end(), [&](const QString &a, const QString &b) {
        if (a.size() != b.size())
            return a.size() < b.size();
        for (int i = 0; i < a.size(); ++i)
            if (a[i] != b[i])
                return alphabet.indexOf(a[i]) < alphabet.indexOf(b[i]);
        return false;
    });
    return labels;
}

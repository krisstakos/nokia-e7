#ifndef DOCIO_H
#define DOCIO_H

#include <QString>
#include <QList>
#include <QStringList>

class QTextDocument;

// The part of a word-processing document this app understands: paragraphs
// (headings, bullet/numbered lists, alignment), runs (bold, italic,
// underline, strike-through, colour) and simple tables.
struct Run {
    QString text;              // \t = tab, \n = line break
    bool b, i, u, s;
    QString color;             // "#rrggbb" or empty
    Run() : b(false), i(false), u(false), s(false) {}
    bool sameFormat(const Run &o) const { return b == o.b && i == o.i && u == o.u && s == o.s && color == o.color; }
};
struct Para {
    int heading;               // 0 body, 1..3
    int list;                  // 0 none, 1 bullet, 2 numbered
    int level;                 // list nesting, 0-based
    int align;                 // 0 left, 1 centre, 2 right, 3 justify
    QList<Run> runs;
    Para() : heading(0), list(0), level(0), align(0) {}
    QString plain() const { QString s; for (int k = 0; k < runs.size(); k++) s += runs[k].text; return s; }
};
typedef QList<Para> Cell;
struct Block {
    bool isTable;
    Para para;
    QList<QList<Cell> > rows;
    Block() : isTable(false) {}
};
struct DocContent {
    QList<Block> blocks;
    bool lossy;                // had things we can't keep (images, footnotes…)
    QStringList dropped;       // what, for the warning
    QString error;
    DocContent() : lossy(false) {}
    void drop(const QString &what) { lossy = true; if (!dropped.contains(what)) dropped << what; }
};

namespace DocIO {
DocContent readDocx(const QString &path);
DocContent readOdt(const QString &path);
bool writeDocx(const QString &path, const DocContent &doc, const QString &original, QString *error);
bool writeOdt(const QString &path, const DocContent &doc, const QString &original, QString *error);

// Plain text with encoding detection; remembers the encoding for saving.
QString readText(const QString &path, QString *codec, bool *crlf, QString *error);
bool writeText(const QString &path, const QString &text, const QString &codec, bool crlf, QString *error);

void setBaseSize(int px);           // body text size; headings scale from it
int headingSize(int level);
void toDocument(QTextDocument *doc, const DocContent &content);
DocContent fromDocument(QTextDocument *doc);
DocContent fromPlainText(const QString &text);
}

#endif

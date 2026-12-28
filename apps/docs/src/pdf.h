#ifndef PDF_H
#define PDF_H

#include <QByteArray>
#include <QString>
#include <QList>
#include <QMap>
#include <QHash>
#include <QImage>
#include <QRectF>
#include <QPair>

// A small PDF reader: enough to show ordinary documents (text, vector
// graphics, JPEG/Flate images) on the phone and pull their text out.
// Fonts are drawn with the phone's own fonts at the PDF's glyph positions.
struct PdfObj {
    enum Type { Null, Bool, Num, Str, Name, Array, Dict, Ref, Op };
    Type t;
    double n;                      // Num / Bool / Ref number
    int gen;
    QByteArray s;                  // Str, Name, Op
    QList<PdfObj> a;
    QMap<QByteArray, PdfObj> d;
    bool hasStream;
    QByteArray stream;             // raw (still encoded) stream data
    PdfObj() : t(Null), n(0), gen(0), hasStream(false) {}
    bool isNum() const { return t == Num; }
    // Clamped: casting an out-of-range double to int is undefined behaviour.
    int toInt() const { return !(n == n) ? 0 : n >= 2147483647.0 ? 2147483647 : n <= -2147483647.0 ? -2147483647 : int(n); }
    PdfObj operator[](const char *k) const { return d.value(k); }
    bool is(const char *name) const { return t == Name && s == name; }
};

class PdfFont;

class PdfDocument
{
public:
    PdfDocument();
    ~PdfDocument();
    bool load(const QString &path);
    QString error() const { return m_error; }
    bool encrypted() const { return m_encrypted; }
    int pageCount() const { return m_pages.size(); }
    QSizeF pageSize(int page) const;              // points, as displayed (rotation applied)
    QImage render(int page, int width);
    // Reading order text: (paragraph, heading level 0..2)
    QList<QPair<QString, int> > paragraphs(int page);
    QString pageText(int page);
    QString title();

    // used by the interpreter
    PdfObj resolve(const PdfObj &o);
    PdfObj object(int num);
    QByteArray streamData(const PdfObj &stm);
    PdfFont *font(const PdfObj &ref);

private:
    struct Page { PdfObj dict, resources; QRectF box; int rotate; };
    void collectPages(const PdfObj &node, PdfObj res, QRectF box, int rotate, int depth);
    PdfObj parseAt(int offset, int num);
    void scanObjects();

    QByteArray m_data;
    QString m_error;
    bool m_encrypted;
    PdfObj m_trailer;
    QHash<int, int> m_offsets;
    QHash<int, QPair<int, int> > m_inStream;      // object -> (object stream, index)
    QHash<int, PdfObj> m_cache;
    QHash<int, QByteArray> m_objStmData;
    QHash<QString, PdfFont *> m_fonts;
    QList<Page> m_pages;
    QHash<int, QList<QPair<QString, int> > > m_textCache;
    int m_depth;
    int m_treeNodes;           // page-tree nodes visited: a tree that lists itself twice would never end
    friend class PdfRenderer;
};

#endif

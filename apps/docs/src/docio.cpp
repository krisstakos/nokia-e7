#include "docio.h"
#include "zip.h"
#include <QXmlStreamReader>
#include <QTextDocument>
#include <QTextCursor>
#include <QTextBlock>
#include <QTextList>
#include <QTextTable>
#include <QTextFrame>
#include <QTextCodec>
#include <QFile>
#include <QMap>
#include <QSet>

namespace {

// Limits for hostile or absurd files: past these the rest is dropped, not loaded.
enum { MaxRows = 1000, MaxCols = 64, MaxBlocks = 40000 };

const QString W = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";

QString attr(const QXmlStreamReader &x, const char *local)
{
    const QXmlStreamAttributes a = x.attributes();
    for (int k = 0; k < a.size(); k++)
        if (a[k].name() == QLatin1String(local)) return a[k].value().toString();
    return QString();
}
bool onValue(const QString &v) { return v.isEmpty() || (v != "0" && v != "false" && v != "off" && v != "none"); }

void appendRun(Para &p, const Run &fmt, const QString &text)
{
    if (text.isEmpty()) return;
    if (!p.runs.isEmpty() && p.runs.last().sameFormat(fmt)) { p.runs.last().text += text; return; }
    Run r = fmt; r.text = text;
    p.runs << r;
}

QString esc(const QString &s)
{
    QString o; o.reserve(s.size() + 8);
    for (int k = 0; k < s.size(); k++) {
        const QChar c = s[k];
        if (c == '&') o += "&amp;"; else if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else if (c.unicode() < 0x20 && c != '\t' && c != '\n') continue;     // not allowed in XML
        else o += c;
    }
    return o;
}

// ======================================================================================
// DOCX
// ======================================================================================
struct DocxStyles {
    QMap<QString, int> heading;             // styleId -> 1..3
    QMap<QString, QString> listNum;         // styleId -> numId (list styles like "List Bullet")
    QMap<QString, int> numFormat;           // "numId:ilvl" -> 1 bullet / 2 number
};

void readDocxStyles(const QByteArray &xml, DocxStyles &st)
{
    QXmlStreamReader x(xml);
    QString id;
    bool inStyle = false;
    while (!x.atEnd()) {
        x.readNext();
        if (x.isDTD()) break;          // never in real files; inline entities could blow up memory
        if (x.isStartElement()) {
            const QStringRef n = x.name();
            if (n == "style") { id = attr(x, "styleId"); inStyle = true; }
            else if (inStyle && n == "name") {
                const QString name = attr(x, "val").toLower();
                if (name == "title") st.heading[id] = 1;
                else if (name.startsWith("heading ")) st.heading[id] = qBound(1, name.mid(8).toInt(), 3);
            } else if (inStyle && n == "numId") st.listNum[id] = attr(x, "val");
        } else if (x.isEndElement() && x.name() == "style") inStyle = false;
    }
}

void readDocxNumbering(const QByteArray &xml, DocxStyles &st)
{
    QXmlStreamReader x(xml);
    QMap<QString, QMap<int, int> > abstracts;    // abstractNumId -> lvl -> kind
    QMap<QString, QString> nums;                // numId -> abstractNumId
    QString abs, num;
    int lvl = 0;
    while (!x.atEnd()) {
        x.readNext();
        if (x.isDTD()) break;          // never in real files; inline entities could blow up memory
        if (!x.isStartElement()) continue;
        const QStringRef n = x.name();
        if (n == "abstractNum") abs = attr(x, "abstractNumId");
        else if (n == "lvl") lvl = attr(x, "ilvl").toInt();
        else if (n == "numFmt" && !abs.isEmpty()) {
            const QString f = attr(x, "val");
            abstracts[abs][lvl] = (f == "bullet" || f == "none") ? 1 : 2;
        } else if (n == "num") { num = attr(x, "numId"); abs.clear(); }
        else if (n == "abstractNumId" && !num.isEmpty()) nums[num] = attr(x, "val");
    }
    for (QMap<QString, QString>::const_iterator it = nums.begin(); it != nums.end(); ++it) {
        const QMap<int, int> &lv = abstracts.value(it.value());
        for (QMap<int, int>::const_iterator l = lv.begin(); l != lv.end(); ++l)
            st.numFormat[it.key() + ":" + QString::number(l.key())] = l.value();
    }
}

} // namespace

DocContent DocIO::readDocx(const QString &path)
{
    DocContent doc;
    ZipReader zip;
    if (!zip.open(path) || !zip.contains("word/document.xml")) { doc.error = "Not a Word document, or it is damaged"; return doc; }
    DocxStyles st;
    if (zip.contains("word/styles.xml")) readDocxStyles(zip.file("word/styles.xml"), st);
    if (zip.contains("word/numbering.xml")) readDocxNumbering(zip.file("word/numbering.xml"), st);

    QXmlStreamReader x(zip.file("word/document.xml"));
    Para para; bool inPara = false, inPPr = false, inRPr = false, inText = false;
    QString numId; int ilvl = 0; QString pStyle;
    Run fmt;
    int tableDepth = 0;
    Block table; QList<Cell> row; Cell cell; bool inCell = false;

    while (!x.atEnd()) {
        if (doc.blocks.size() >= MaxBlocks) { doc.drop("the rest of a very long document"); break; }
        x.readNext();
        if (x.isDTD()) break;          // never in real files; inline entities could blow up memory
        if (x.isStartElement()) {
            const QStringRef n = x.name();
            if (n == "p") { para = Para(); inPara = true; numId.clear(); ilvl = 0; pStyle.clear(); }
            else if (n == "pPr") inPPr = true;
            else if (n == "pStyle") pStyle = attr(x, "val");
            else if (n == "numId" && inPPr) numId = attr(x, "val");
            else if (n == "ilvl" && inPPr) ilvl = attr(x, "val").toInt();
            else if (n == "jc" && inPPr && !inRPr) {
                const QString v = attr(x, "val");
                para.align = (v == "center") ? 1 : (v == "right" || v == "end") ? 2 : (v == "both" || v == "distribute") ? 3 : 0;
            }
            else if (n == "r") fmt = Run();
            else if (n == "rPr") inRPr = true;
            else if (inRPr && !inPPr) {
                if (n == "b") fmt.b = onValue(attr(x, "val"));
                else if (n == "i") fmt.i = onValue(attr(x, "val"));
                else if (n == "u") fmt.u = onValue(attr(x, "val"));
                else if (n == "strike" || n == "dstrike") fmt.s = onValue(attr(x, "val"));
                else if (n == "color") { const QString c = attr(x, "val"); fmt.color = (c.size() == 6 && c != "000000") ? "#" + c.toLower() : QString(); }
            }
            else if (n == "t" && inPara) inText = true;
            else if (n == "tab" && inPara && !inPPr) appendRun(para, fmt, "\t");
            else if ((n == "br" || n == "cr") && inPara) appendRun(para, fmt, "\n");
            else if (n == "drawing" || n == "pict" || n == "object") {
                Run gray; gray.i = true; gray.color = "#888888";
                appendRun(para, gray, "[image]");
                doc.drop("images");
                x.skipCurrentElement();
            }
            else if (n == "footnoteReference" || n == "endnoteReference") doc.drop("footnotes");
            else if (n == "commentReference") doc.drop("comments");
            else if (n == "sectPr" && !inPPr) x.skipCurrentElement();
            else if (n == "tbl") {
                if (++tableDepth == 1) { table = Block(); table.isTable = true; }
                else doc.drop("nested tables");
            }
            else if (n == "tr" && tableDepth == 1) row.clear();
            else if (n == "tc" && tableDepth == 1) { cell.clear(); inCell = true; }
        } else if (x.isEndElement()) {
            const QStringRef n = x.name();
            if (n == "t") inText = false;
            else if (n == "rPr") inRPr = false;
            else if (n == "pPr") inPPr = false;
            else if (n == "p" && inPara) {
                inPara = false;
                if (st.heading.contains(pStyle)) para.heading = st.heading.value(pStyle);
                if (numId.isEmpty() && st.listNum.contains(pStyle)) numId = st.listNum.value(pStyle);
                if (!numId.isEmpty() && numId != "0") {
                    para.list = st.numFormat.value(numId + ":" + QString::number(ilvl), 1);
                    para.level = qBound(0, ilvl, 4);
                }
                if (tableDepth > 0 && inCell) cell << para;
                else { Block b; b.para = para; doc.blocks << b; }
            }
            else if (n == "tc" && tableDepth == 1) { if (row.size() < MaxCols) row << cell; inCell = false; }
            else if (n == "tr" && tableDepth == 1) { if (table.rows.size() < MaxRows) table.rows << row; }
            else if (n == "tbl") { if (--tableDepth == 0) doc.blocks << table; }
        } else if (x.isCharacters() && inText) {
            appendRun(para, fmt, x.text().toString());
        }
    }
    if (x.hasError() && doc.blocks.isEmpty()) doc.error = "Couldn't read this document: " + x.errorString();
    return doc;
}

namespace {

QString docxRuns(const Para &p)
{
    QString o;
    for (int k = 0; k < p.runs.size(); k++) {
        const Run &r = p.runs[k];
        QString pr;
        if (r.b && !p.heading) pr += "<w:b/>";
        if (r.i) pr += "<w:i/>";
        if (r.u) pr += "<w:u w:val=\"single\"/>";
        if (r.s) pr += "<w:strike/>";
        if (!r.color.isEmpty()) pr += "<w:color w:val=\"" + r.color.mid(1).toUpper() + "\"/>";
        o += "<w:r>";
        if (!pr.isEmpty()) o += "<w:rPr>" + pr + "</w:rPr>";
        QString chunk;
        for (int c = 0; c <= r.text.size(); c++) {
            const QChar ch = c < r.text.size() ? r.text[c] : QChar('\n');
            if (ch == '\t' || ch == '\n' || c == r.text.size()) {
                if (!chunk.isEmpty()) o += "<w:t xml:space=\"preserve\">" + esc(chunk) + "</w:t>";
                chunk.clear();
                if (c < r.text.size()) o += ch == '\t' ? "<w:tab/>" : "<w:br/>";
            } else chunk += ch;
        }
        o += "</w:r>";
    }
    return o;
}

QString docxPara(const Para &p)
{
    QString pr;
    if (p.heading) pr += QString("<w:pStyle w:val=\"Heading%1\"/>").arg(p.heading);
    if (p.list) pr += QString("<w:numPr><w:ilvl w:val=\"%1\"/><w:numId w:val=\"%2\"/></w:numPr>").arg(p.level).arg(p.list == 1 ? 9001 : 9002);
    static const char *jc[] = { "", "center", "right", "both" };
    if (p.align) pr += QString("<w:jc w:val=\"%1\"/>").arg(jc[p.align]);
    return "<w:p>" + (pr.isEmpty() ? QString() : "<w:pPr>" + pr + "</w:pPr>") + docxRuns(p) + "</w:p>";
}

QString docxBody(const DocContent &doc)
{
    QString o;
    for (int k = 0; k < doc.blocks.size(); k++) {
        const Block &b = doc.blocks[k];
        if (!b.isTable) { o += docxPara(b.para); continue; }
        int cols = 0;
        for (int r = 0; r < b.rows.size(); r++) cols = qMax(cols, b.rows[r].size());
        o += "<w:tbl><w:tblPr><w:tblW w:w=\"5000\" w:type=\"pct\"/><w:tblBorders>";
        const char *sides[] = { "top", "left", "bottom", "right", "insideH", "insideV" };
        for (int s = 0; s < 6; s++) o += QString("<w:%1 w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"999999\"/>").arg(sides[s]);
        o += "</w:tblBorders><w:tblCellMar><w:left w:w=\"80\" w:type=\"dxa\"/><w:right w:w=\"80\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr><w:tblGrid>";
        for (int c = 0; c < cols; c++) o += QString("<w:gridCol w:w=\"%1\"/>").arg(9000 / qMax(1, cols));
        o += "</w:tblGrid>";
        for (int r = 0; r < b.rows.size(); r++) {
            o += "<w:tr>";
            for (int c = 0; c < cols; c++) {
                o += "<w:tc><w:tcPr><w:tcW w:w=\"0\" w:type=\"auto\"/></w:tcPr>";
                const Cell cell = c < b.rows[r].size() ? b.rows[r][c] : Cell();
                if (cell.isEmpty()) o += "<w:p/>";
                for (int p = 0; p < cell.size(); p++) o += docxPara(cell[p]);
                o += "</w:tc>";
            }
            o += "</w:tr>";
        }
        o += "</w:tbl>";
    }
    return o;
}

const char *kDocxStyles =
    "<w:style w:type=\"paragraph\" w:styleId=\"Heading1\"><w:name w:val=\"heading 1\"/><w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/>"
    "<w:pPr><w:keepNext/><w:spacing w:before=\"360\" w:after=\"120\"/><w:outlineLvl w:val=\"0\"/></w:pPr><w:rPr><w:b/><w:sz w:val=\"36\"/></w:rPr></w:style>"
    "<w:style w:type=\"paragraph\" w:styleId=\"Heading2\"><w:name w:val=\"heading 2\"/><w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/>"
    "<w:pPr><w:keepNext/><w:spacing w:before=\"240\" w:after=\"80\"/><w:outlineLvl w:val=\"1\"/></w:pPr><w:rPr><w:b/><w:sz w:val=\"30\"/></w:rPr></w:style>"
    "<w:style w:type=\"paragraph\" w:styleId=\"Heading3\"><w:name w:val=\"heading 3\"/><w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/>"
    "<w:pPr><w:keepNext/><w:spacing w:before=\"200\" w:after=\"60\"/><w:outlineLvl w:val=\"2\"/></w:pPr><w:rPr><w:b/><w:sz w:val=\"26\"/></w:rPr></w:style>";

QString docxAbstractNums()
{
    QString o;
    for (int kind = 0; kind < 2; kind++) {
        o += QString("<w:abstractNum w:abstractNumId=\"%1\"><w:multiLevelType w:val=\"hybridMultilevel\"/>").arg(9001 + kind);
        for (int l = 0; l < 5; l++) {
            o += QString("<w:lvl w:ilvl=\"%1\"><w:start w:val=\"1\"/>").arg(l);
            if (kind == 0) o += QString("<w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"%1\"/>").arg(QString(l % 2 ? QChar(0x25E6) : QChar(0x2022)));
            else o += QString("<w:numFmt w:val=\"%1\"/><w:lvlText w:val=\"%%2.\"/>").arg(l % 2 ? "lowerLetter" : "decimal").arg(l + 1);
            o += QString("<w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%1\" w:hanging=\"360\"/></w:pPr></w:lvl>").arg(720 * (l + 1));
        }
        o += "</w:abstractNum>";
    }
    return o;
}
QString docxNums() { return "<w:num w:numId=\"9001\"><w:abstractNumId w:val=\"9001\"/></w:num><w:num w:numId=\"9002\"><w:abstractNumId w:val=\"9002\"/></w:num>"; }

const char *kXmlHead = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";

} // namespace

bool DocIO::writeDocx(const QString &path, const DocContent &doc, const QString &original, QString *error)
{
    ZipReader orig;
    const bool haveOrig = !original.isEmpty() && orig.open(original) && orig.contains("word/document.xml");
    ZipWriter zip;
    const QString body = docxBody(doc);

    if (!haveOrig) {
        zip.add("[Content_Types].xml", (QString(kXmlHead) +
            "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
            "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
            "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
            "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
            "<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>"
            "<Override PartName=\"/word/numbering.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml\"/>"
            "</Types>").toUtf8());
        zip.add("_rels/.rels", (QString(kXmlHead) +
            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
            "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>"
            "</Relationships>").toUtf8());
        zip.add("word/_rels/document.xml.rels", (QString(kXmlHead) +
            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
            "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
            "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering\" Target=\"numbering.xml\"/>"
            "</Relationships>").toUtf8());
        zip.add("word/document.xml", (QString(kXmlHead) +
            "<w:document xmlns:w=\"" + W + "\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><w:body>" + body +
            "<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/><w:pgMar w:top=\"1440\" w:right=\"1440\" w:bottom=\"1440\" w:left=\"1440\" w:header=\"708\" w:footer=\"708\" w:gutter=\"0\"/></w:sectPr>"
            "</w:body></w:document>").toUtf8());
        zip.add("word/styles.xml", (QString(kXmlHead) +
            "<w:styles xmlns:w=\"" + W + "\"><w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"Calibri\" w:hAnsi=\"Calibri\" w:cs=\"Calibri\"/><w:sz w:val=\"22\"/></w:rPr></w:rPrDefault>"
            "<w:pPrDefault><w:pPr><w:spacing w:after=\"160\" w:line=\"264\" w:lineRule=\"auto\"/></w:pPr></w:pPrDefault></w:docDefaults>"
            "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/><w:qFormat/></w:style>" + kDocxStyles + "</w:styles>").toUtf8());
        zip.add("word/numbering.xml", (QString(kXmlHead) + "<w:numbering xmlns:w=\"" + W + "\">" + docxAbstractNums() + docxNums() + "</w:numbering>").toUtf8());
    } else {
        // Keep every other part of the original (styles, page setup, headers…),
        // replacing the body and adding our list and heading definitions.
        QString docXml = QString::fromUtf8(orig.file("word/document.xml"));
        const int bodyAt = docXml.indexOf("<w:body");
        const int rootEnd = docXml.lastIndexOf('>', bodyAt);
        QString root = bodyAt > 0 ? docXml.left(rootEnd + 1) : QString(kXmlHead) + "<w:document xmlns:w=\"" + W + "\">";
        QString sect;
        const int s0 = docXml.lastIndexOf("<w:sectPr"), s1 = docXml.lastIndexOf("</w:sectPr>");
        if (s0 > 0 && s1 > s0) sect = docXml.mid(s0, s1 + 11 - s0);
        const QString newDoc = root + "<w:body>" + body + sect + "</w:body></w:document>";

        QString styles = QString::fromUtf8(orig.file("word/styles.xml"));
        if (!styles.isEmpty() && !styles.contains("w:styleId=\"Heading1\"")) styles.replace("</w:styles>", QString(kDocxStyles) + "</w:styles>");

        QString numbering = QString::fromUtf8(orig.file("word/numbering.xml"));
        const bool hadNumbering = !numbering.isEmpty();
        if (!hadNumbering) numbering = QString(kXmlHead) + "<w:numbering xmlns:w=\"" + W + "\">" + docxAbstractNums() + docxNums() + "</w:numbering>";
        else if (!numbering.contains("w:abstractNumId=\"9001\"")) {
            int at = numbering.indexOf("<w:num ");
            if (at < 0) at = numbering.indexOf("<w:num>");
            if (at < 0) at = numbering.indexOf("</w:numbering>");
            numbering.insert(at, docxAbstractNums());
            numbering.replace("</w:numbering>", docxNums() + "</w:numbering>");
        }
        QString rels = QString::fromUtf8(orig.file("word/_rels/document.xml.rels"));
        QString types = QString::fromUtf8(orig.file("[Content_Types].xml"));
        if (!hadNumbering) {
            rels.replace("</Relationships>", "<Relationship Id=\"rIdNum9001\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering\" Target=\"numbering.xml\"/></Relationships>");
            types.replace("</Types>", "<Override PartName=\"/word/numbering.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml\"/></Types>");
        }
        const QStringList names = orig.names();
        for (int k = 0; k < names.size(); k++) {
            const QString &n = names[k];
            if (n == "word/document.xml") zip.add(n, newDoc.toUtf8());
            else if (n == "word/styles.xml" && !styles.isEmpty()) zip.add(n, styles.toUtf8());
            else if (n == "word/numbering.xml") zip.add(n, numbering.toUtf8());
            else if (n == "word/_rels/document.xml.rels") zip.add(n, rels.toUtf8());
            else if (n == "[Content_Types].xml") zip.add(n, types.toUtf8());
            else zip.add(n, orig.file(n));
        }
        if (!hadNumbering) zip.add("word/numbering.xml", numbering.toUtf8());
    }
    if (!zip.save(path)) { if (error) *error = "Couldn't write " + path; return false; }
    return true;
}

// ======================================================================================
// ODT
// ======================================================================================
namespace {

struct OdfStyle {
    QString parent, listStyle;
    int outline;          // default-outline-level (headings)
    int align;            // -1 unset
    int b, i, u, s;       // -1 unset, 0 off, 1 on
    QString color;
    OdfStyle() : outline(0), align(-1), b(-1), i(-1), u(-1), s(-1) {}
};
struct OdfStyles {
    QMap<QString, OdfStyle> styles;
    QMap<QString, QMap<int, int> > lists;      // list style -> level(1-based) -> 1 bullet / 2 number

    // Text formatting of a style with its parents applied.
    void apply(const QString &name, Run &r, int depth = 0) const
    {
        if (name.isEmpty() || depth > 10 || !styles.contains(name)) return;
        const OdfStyle &st = styles[name];
        apply(st.parent, r, depth + 1);
        if (st.b >= 0) r.b = st.b; if (st.i >= 0) r.i = st.i;
        if (st.u >= 0) r.u = st.u; if (st.s >= 0) r.s = st.s;
        if (!st.color.isEmpty()) r.color = st.color == "#000000" ? QString() : st.color;
    }
    int outline(const QString &name, int depth = 0) const
    {
        if (name.isEmpty() || depth > 10 || !styles.contains(name)) return 0;
        const OdfStyle &st = styles[name];
        return st.outline ? st.outline : outline(st.parent, depth + 1);
    }
    int align(const QString &name, int depth = 0) const
    {
        if (name.isEmpty() || depth > 10 || !styles.contains(name)) return 0;
        const OdfStyle &st = styles[name];
        return st.align >= 0 ? st.align : align(st.parent, depth + 1);
    }
    QString listStyle(const QString &name, int depth = 0) const
    {
        if (name.isEmpty() || depth > 10 || !styles.contains(name)) return QString();
        const OdfStyle &st = styles[name];
        return !st.listStyle.isEmpty() ? st.listStyle : listStyle(st.parent, depth + 1);
    }
};

void readOdfStyles(const QByteArray &xml, OdfStyles &out)
{
    QXmlStreamReader x(xml);
    QString cur, list;
    while (!x.atEnd()) {
        x.readNext();
        if (x.isDTD()) break;          // never in real files; inline entities could blow up memory
        if (x.isStartElement()) {
            const QStringRef n = x.name();
            if (n == "style" && x.namespaceUri().toString().contains("style:1.0")) {
                cur = attr(x, "name");
                OdfStyle st;
                st.parent = attr(x, "parent-style-name");
                st.listStyle = attr(x, "list-style-name");
                st.outline = attr(x, "default-outline-level").toInt();
                out.styles[cur] = st;
            } else if (n == "text-properties" && !cur.isEmpty()) {
                OdfStyle &st = out.styles[cur];
                const QString fw = attr(x, "font-weight"), fs = attr(x, "font-style"),
                              us = attr(x, "text-underline-style"), ls = attr(x, "text-line-through-style"), c = attr(x, "color");
                if (!fw.isEmpty()) st.b = (fw == "bold" || fw.toInt() >= 600) ? 1 : 0;
                if (!fs.isEmpty()) st.i = (fs == "italic" || fs == "oblique") ? 1 : 0;
                if (!us.isEmpty()) st.u = us != "none" ? 1 : 0;
                if (!ls.isEmpty()) st.s = ls != "none" ? 1 : 0;
                if (c.startsWith('#')) st.color = c.toLower();
            } else if (n == "paragraph-properties" && !cur.isEmpty()) {
                const QString a = attr(x, "text-align");
                if (!a.isEmpty()) out.styles[cur].align = a == "center" ? 1 : (a == "end" || a == "right") ? 2 : a == "justify" ? 3 : 0;
            } else if (n == "list-style") list = attr(x, "name");
            else if ((n == "list-level-style-bullet" || n == "list-level-style-number" || n == "list-level-style-image") && !list.isEmpty())
                out.lists[list][attr(x, "level").toInt()] = n == "list-level-style-number" ? 2 : 1;
        } else if (x.isEndElement()) {
            if (x.name() == "style") cur.clear();
            else if (x.name() == "list-style") list.clear();
        }
    }
}

} // namespace

DocContent DocIO::readOdt(const QString &path)
{
    DocContent doc;
    ZipReader zip;
    if (!zip.open(path) || !zip.contains("content.xml")) { doc.error = "Not an OpenDocument text, or it is damaged"; return doc; }
    OdfStyles st;
    if (zip.contains("styles.xml")) readOdfStyles(zip.file("styles.xml"), st);
    const QByteArray content = zip.file("content.xml");
    readOdfStyles(content, st);              // automatic styles

    QXmlStreamReader x(content);
    bool inBody = false, inPara = false;
    Para para;
    QList<Run> fmtStack;
    QStringList listStyles;                  // nesting of text:list
    int tableDepth = 0;
    Block table; QList<Cell> row; Cell cell; bool inCell = false;

    while (!x.atEnd()) {
        if (doc.blocks.size() >= MaxBlocks) { doc.drop("the rest of a very long document"); break; }
        x.readNext();
        if (x.isDTD()) break;          // never in real files; inline entities could blow up memory
        if (x.isStartElement()) {
            const QStringRef n = x.name();
            if (n == "text" && x.namespaceUri().toString().contains("office:1.0")) { inBody = true; continue; }
            if (!inBody) continue;
            if (n == "p" || n == "h") {
                para = Para(); inPara = true;
                const QString sn = attr(x, "style-name");
                Run base; st.apply(sn, base);
                fmtStack.clear(); fmtStack << base;
                para.heading = n == "h" ? qBound(1, attr(x, "outline-level").toInt() ? attr(x, "outline-level").toInt() : st.outline(sn), 3)
                                        : qMin(3, st.outline(sn));
                para.align = st.align(sn);
                if (!listStyles.isEmpty()) {
                    QString ls;
                    for (int k = listStyles.size() - 1; k >= 0 && ls.isEmpty(); k--) ls = listStyles[k];
                    if (ls.isEmpty()) ls = st.listStyle(sn);
                    const int level = listStyles.size();
                    para.list = st.lists.value(ls).value(level, st.lists.value(ls).value(1, 1));
                    para.level = qMin(level - 1, 4);
                }
                if (para.heading) { para.list = 0; }
            }
            else if (n == "span" && inPara) { Run r = fmtStack.last(); st.apply(attr(x, "style-name"), r); fmtStack << r; }
            else if (n == "s" && inPara) appendRun(para, fmtStack.last(), QString(qBound(1, attr(x, "c").toInt(), 200), ' '));
            else if (n == "tab" && inPara) appendRun(para, fmtStack.last(), "\t");
            else if (n == "line-break" && inPara) appendRun(para, fmtStack.last(), "\n");
            else if (n == "list") listStyles << attr(x, "style-name");
            else if (n == "frame" || n == "image") {
                if (inPara) { Run g; g.i = true; g.color = "#888888"; appendRun(para, g, "[image]"); }
                doc.drop("images");
                x.skipCurrentElement();
            }
            else if (n == "note") { doc.drop("footnotes"); x.skipCurrentElement(); }
            else if (n == "annotation") { doc.drop("comments"); x.skipCurrentElement(); }
            else if (n == "sequence-decls" || n == "tracked-changes" || n == "table-of-content" || n == "bookmark-start") {
                if (n == "table-of-content") doc.drop("table of contents");
                if (n != "bookmark-start") x.skipCurrentElement();
            }
            else if (n == "table" && x.namespaceUri().toString().contains("table:1.0")) {
                if (++tableDepth == 1) { table = Block(); table.isTable = true; }
                else doc.drop("nested tables");
            }
            else if (n == "table-row" && tableDepth == 1) row.clear();
            else if (n == "table-cell" && tableDepth == 1) { cell.clear(); inCell = true; }
            else if (n == "covered-table-cell" && tableDepth == 1) { row << Cell(); x.skipCurrentElement(); }
        } else if (x.isEndElement()) {
            if (!inBody) continue;
            const QStringRef n = x.name();
            if ((n == "p" || n == "h") && inPara) {
                inPara = false;
                if (tableDepth > 0 && inCell) cell << para;
                else { Block b; b.para = para; doc.blocks << b; }
            }
            else if (n == "span" && inPara && fmtStack.size() > 1) fmtStack.removeLast();
            else if (n == "list" && !listStyles.isEmpty()) listStyles.removeLast();
            else if (n == "table-cell" && tableDepth == 1) { if (row.size() < MaxCols) row << cell; inCell = false; }
            else if (n == "table-row" && tableDepth == 1) { if (table.rows.size() < MaxRows) table.rows << row; }
            else if (n == "table" && x.namespaceUri().toString().contains("table:1.0")) { if (--tableDepth == 0) doc.blocks << table; }
            else if (n == "text" && x.namespaceUri().toString().contains("office:1.0")) inBody = false;
        } else if (x.isCharacters() && inPara) {
            // ODF: runs of white space count as one space.
            QString t = x.text().toString();
            t.replace(QRegExp("[\\s]+"), " ");
            appendRun(para, fmtStack.last(), t);
        }
    }
    if (x.hasError() && doc.blocks.isEmpty()) doc.error = "Couldn't read this document: " + x.errorString();
    return doc;
}

namespace {

const char *kOdfNs =
    " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
    " xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
    " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
    " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
    " xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\" office:version=\"1.2\"";

struct OdtWriter {
    QMap<QString, QString> textStyles;      // key -> name
    QMap<QString, QString> paraStyles;
    QString autoStyles;

    QString textStyle(const Run &r)
    {
        if (!r.b && !r.i && !r.u && !r.s && r.color.isEmpty()) return QString();
        const QString key = QString("%1%2%3%4%5").arg(r.b).arg(r.i).arg(r.u).arg(r.s).arg(r.color);
        if (textStyles.contains(key)) return textStyles[key];
        const QString name = QString("T%1").arg(textStyles.size() + 1);
        textStyles[key] = name;
        QString p;
        if (r.b) p += " fo:font-weight=\"bold\" style:font-weight-asian=\"bold\" style:font-weight-complex=\"bold\"";
        if (r.i) p += " fo:font-style=\"italic\" style:font-style-asian=\"italic\" style:font-style-complex=\"italic\"";
        if (r.u) p += " style:text-underline-style=\"solid\" style:text-underline-width=\"auto\" style:text-underline-color=\"font-color\"";
        if (r.s) p += " style:text-line-through-style=\"solid\"";
        if (!r.color.isEmpty()) p += " fo:color=\"" + r.color + "\"";
        autoStyles += "<style:style style:name=\"" + name + "\" style:family=\"text\"><style:text-properties" + p + "/></style:style>";
        return name;
    }
    QString paraStyle(const Para &p)
    {
        const QString parent = p.heading ? QString("Heading_20_%1").arg(p.heading) : QString("Standard");
        if (!p.align) return parent;
        const QString key = parent + QString::number(p.align);
        if (paraStyles.contains(key)) return paraStyles[key];
        const QString name = QString("P%1").arg(paraStyles.size() + 1);
        paraStyles[key] = name;
        static const char *al[] = { "start", "center", "end", "justify" };
        autoStyles += "<style:style style:name=\"" + name + "\" style:family=\"paragraph\" style:parent-style-name=\"" + parent +
                      "\"><style:paragraph-properties fo:text-align=\"" + al[p.align] + "\"/></style:style>";
        return name;
    }
    QString runs(const Para &p)
    {
        QString o;
        for (int k = 0; k < p.runs.size(); k++) {
            const Run &r = p.runs[k];
            QString t;
            for (int c = 0; c < r.text.size(); c++) {
                const QChar ch = r.text[c];
                if (ch == '\t') t += "<text:tab/>";
                else if (ch == '\n') t += "<text:line-break/>";
                else if (ch == ' ' && (c == 0 || r.text[c - 1] == ' ')) {
                    int n = 0;
                    while (c < r.text.size() && r.text[c] == ' ') { n++; c++; }
                    c--;
                    t += QString("<text:s text:c=\"%1\"/>").arg(n);
                } else t += esc(QString(ch));
            }
            const QString ts = textStyle(r);
            o += ts.isEmpty() ? t : "<text:span text:style-name=\"" + ts + "\">" + t + "</text:span>";
        }
        return o;
    }
    QString para(const Para &p)
    {
        const QString sn = paraStyle(p);
        if (p.heading) return QString("<text:h text:style-name=\"%1\" text:outline-level=\"%2\">").arg(sn).arg(p.heading) + runs(p) + "</text:h>";
        return "<text:p text:style-name=\"" + sn + "\">" + runs(p) + "</text:p>";
    }
    QString body(const DocContent &doc)
    {
        QString o;
        int k = 0;
        while (k < doc.blocks.size()) {
            const Block &b = doc.blocks[k];
            if (b.isTable) {
                int cols = 0;
                for (int r = 0; r < b.rows.size(); r++) cols = qMax(cols, b.rows[r].size());
                o += QString("<table:table table:name=\"Table%1\" table:style-name=\"Tbl\"><table:table-column table:number-columns-repeated=\"%2\"/>").arg(k + 1).arg(cols);
                for (int r = 0; r < b.rows.size(); r++) {
                    o += "<table:table-row>";
                    for (int c = 0; c < cols; c++) {
                        o += "<table:table-cell table:style-name=\"Cell\" office:value-type=\"string\">";
                        const Cell cell = c < b.rows[r].size() ? b.rows[r][c] : Cell();
                        if (cell.isEmpty()) o += "<text:p text:style-name=\"Standard\"/>";
                        for (int p = 0; p < cell.size(); p++) o += para(cell[p]);
                        o += "</table:table-cell>";
                    }
                    o += "</table:table-row>";
                }
                o += "</table:table>";
                k++;
            } else if (b.para.list) {
                const int kind = b.para.list;
                o += QString("<text:list text:style-name=\"%1\">").arg(kind == 1 ? "LB" : "LN");
                while (k < doc.blocks.size() && !doc.blocks[k].isTable && doc.blocks[k].para.list == kind) {
                    const Para &p = doc.blocks[k].para;
                    o += "<text:list-item>";
                    for (int l = 0; l < p.level; l++) o += "<text:list><text:list-item>";
                    o += para(p);
                    for (int l = 0; l < p.level; l++) o += "</text:list-item></text:list>";
                    o += "</text:list-item>";
                    k++;
                }
                o += "</text:list>";
            } else { o += para(b.para); k++; }
        }
        return o;
    }
    static QString listStyles()
    {
        QString o = "<text:list-style style:name=\"LB\">";
        for (int l = 1; l <= 5; l++)
            o += QString("<text:list-level-style-bullet text:level=\"%1\" text:bullet-char=\"%2\"><style:list-level-properties text:list-level-position-and-space-mode=\"label-alignment\">"
                         "<style:list-level-label-alignment text:label-followed-by=\"listtab\" fo:text-indent=\"-0.25in\" fo:margin-left=\"%3in\"/></style:list-level-properties></text:list-level-style-bullet>")
                     .arg(l).arg(QString(l % 2 ? QChar(0x2022) : QChar(0x25E6))).arg(0.25 + 0.25 * l);
        o += "</text:list-style><text:list-style style:name=\"LN\">";
        for (int l = 1; l <= 5; l++)
            o += QString("<text:list-level-style-number text:level=\"%1\" style:num-suffix=\".\" style:num-format=\"%2\"><style:list-level-properties text:list-level-position-and-space-mode=\"label-alignment\">"
                         "<style:list-level-label-alignment text:label-followed-by=\"listtab\" fo:text-indent=\"-0.25in\" fo:margin-left=\"%3in\"/></style:list-level-properties></text:list-level-style-number>")
                     .arg(l).arg(l % 2 ? "1" : "a").arg(0.25 + 0.25 * l);
        return o + "</text:list-style>";
    }
};

const char *kOdtStyles =
    "<style:default-style style:family=\"paragraph\"><style:paragraph-properties fo:margin-bottom=\"0.08in\"/><style:text-properties fo:font-size=\"12pt\"/></style:default-style>"
    "<style:style style:name=\"Standard\" style:family=\"paragraph\" style:class=\"text\"/>"
    "<style:style style:name=\"Heading\" style:family=\"paragraph\" style:parent-style-name=\"Standard\" style:next-style-name=\"Standard\" style:class=\"text\">"
    "<style:paragraph-properties fo:margin-top=\"0.17in\" fo:margin-bottom=\"0.08in\" fo:keep-with-next=\"always\"/><style:text-properties fo:font-size=\"14pt\" fo:font-weight=\"bold\"/></style:style>"
    "<style:style style:name=\"Heading_20_1\" style:display-name=\"Heading 1\" style:family=\"paragraph\" style:parent-style-name=\"Heading\" style:default-outline-level=\"1\" style:class=\"text\"><style:text-properties fo:font-size=\"20pt\" fo:font-weight=\"bold\"/></style:style>"
    "<style:style style:name=\"Heading_20_2\" style:display-name=\"Heading 2\" style:family=\"paragraph\" style:parent-style-name=\"Heading\" style:default-outline-level=\"2\" style:class=\"text\"><style:text-properties fo:font-size=\"16pt\" fo:font-weight=\"bold\"/></style:style>"
    "<style:style style:name=\"Heading_20_3\" style:display-name=\"Heading 3\" style:family=\"paragraph\" style:parent-style-name=\"Heading\" style:default-outline-level=\"3\" style:class=\"text\"><style:text-properties fo:font-size=\"14pt\" fo:font-weight=\"bold\"/></style:style>";

} // namespace

bool DocIO::writeOdt(const QString &path, const DocContent &doc, const QString &original, QString *error)
{
    OdtWriter w;
    const QString body = w.body(doc);
    const QString content = QString("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-content") + kOdfNs + "><office:automatic-styles>" +
        w.autoStyles + OdtWriter::listStyles() +
        "<style:style style:name=\"Tbl\" style:family=\"table\"><style:table-properties style:width=\"6.5in\" table:align=\"margins\"/></style:style>"
        "<style:style style:name=\"Cell\" style:family=\"table-cell\"><style:table-cell-properties fo:padding=\"0.04in\" fo:border=\"0.5pt solid #999999\"/></style:style>"
        "</office:automatic-styles><office:body><office:text>" + body + "</office:text></office:body></office:document-content>";

    ZipReader orig;
    const bool haveOrig = !original.isEmpty() && orig.open(original) && orig.contains("content.xml");
    ZipWriter zip;
    zip.add("mimetype", "application/vnd.oasis.opendocument.text");
    if (haveOrig) {
        const QStringList names = orig.names();
        for (int k = 0; k < names.size(); k++) {
            const QString &n = names[k];
            if (n == "mimetype") continue;
            zip.add(n, n == "content.xml" ? content.toUtf8() : orig.file(n));
        }
    } else {
        zip.add("content.xml", content.toUtf8());
        zip.add("styles.xml", (QString("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-styles") + kOdfNs + "><office:styles>" + kOdtStyles +
            "</office:styles><office:automatic-styles><style:page-layout style:name=\"pm1\"><style:page-layout-properties fo:page-width=\"21cm\" fo:page-height=\"29.7cm\""
            " fo:margin-top=\"2cm\" fo:margin-bottom=\"2cm\" fo:margin-left=\"2cm\" fo:margin-right=\"2cm\"/></style:page-layout></office:automatic-styles>"
            "<office:master-styles><style:master-page style:name=\"Standard\" style:page-layout-name=\"pm1\"/></office:master-styles></office:document-styles>").toUtf8());
        zip.add("META-INF/manifest.xml", QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.2\">"
            "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.2\" manifest:media-type=\"application/vnd.oasis.opendocument.text\"/>"
            "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/>"
            "<manifest:file-entry manifest:full-path=\"styles.xml\" manifest:media-type=\"text/xml\"/>"
            "</manifest:manifest>"));
    }
    if (!zip.save(path)) { if (error) *error = "Couldn't write " + path; return false; }
    return true;
}

// ======================================================================================
// Plain text
// ======================================================================================
QString DocIO::readText(const QString &path, QString *codecName, bool *crlf, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { if (error) *error = "Couldn't open the file"; return QString(); }
    if (f.size() > 8 * 1024 * 1024) { if (error) *error = "This text file is too big for the phone (over 8 MB)"; return QString(); }
    const QByteArray b = f.readAll();
    if (f.error() != QFile::NoError) { if (error) *error = f.errorString(); return QString(); }
    *crlf = b.contains("\r\n");
    QString text;
    if (b.startsWith("\xEF\xBB\xBF")) { *codecName = "UTF-8 BOM"; text = QString::fromUtf8(b.mid(3)); }
    else if (b.startsWith("\xFF\xFE") || b.startsWith("\xFE\xFF")) { *codecName = b.startsWith("\xFF\xFE") ? "UTF-16LE" : "UTF-16BE"; text = QTextCodec::codecForName("UTF-16")->toUnicode(b); }
    else {
        QTextCodec::ConverterState state;
        text = QTextCodec::codecForName("UTF-8")->toUnicode(b.constData(), b.size(), &state);
        if (state.invalidChars == 0) *codecName = "UTF-8";
        else {
            int high = 0;
            for (int k = 0; k < b.size(); k++) if (uchar(b[k]) >= 0xC0) high++;
            *codecName = high > b.size() / 20 ? "Windows-1251" : "Windows-1252";
            QTextCodec *c = QTextCodec::codecForName(codecName->toLatin1());
            text = c ? c->toUnicode(b) : QString::fromLatin1(b);
        }
    }
    text.replace("\r\n", "\n");
    text.replace('\r', '\n');
    return text;
}

bool DocIO::writeText(const QString &path, const QString &text, const QString &codecName, bool crlf, QString *error)
{
    QString t = text;
    if (crlf) t.replace("\n", "\r\n");
    QByteArray b;
    QTextCodec *c = QTextCodec::codecForName(codecName == "UTF-8 BOM" ? "UTF-8" : codecName.toLatin1());
    if (!c || !c->canEncode(t)) c = QTextCodec::codecForName("UTF-8");
    if (codecName == "UTF-8 BOM") b = "\xEF\xBB\xBF";
    if (codecName == "UTF-16LE" || codecName == "UTF-16BE") {
        QTextCodec::ConverterState state(QTextCodec::IgnoreHeader);
        b = codecName == "UTF-16LE" ? QByteArray("\xFF\xFE", 2) : QByteArray("\xFE\xFF", 2);
        b += c->fromUnicode(t.constData(), t.size(), &state);
    } else {
        b += c->fromUnicode(t);
    }
    const QString tmp = path + ".part";
    QFile f(tmp);
    if (!f.open(QIODevice::WriteOnly) || f.write(b) != b.size()) { if (error) *error = "Couldn't write " + path; f.remove(); return false; }
    f.close();
    QFile::remove(path);
    return QFile::rename(tmp, path);
}

// ======================================================================================
// QTextDocument <-> model
// ======================================================================================
namespace {
const int HeadingProperty = QTextFormat::UserProperty + 1;
int g_base = 18;

QTextCharFormat charFormat(const Run &r, int heading)
{
    QTextCharFormat f;
    f.setFontWeight(r.b || heading ? QFont::Bold : QFont::Normal);
    f.setFontItalic(r.i);
    f.setFontUnderline(r.u);
    f.setFontStrikeOut(r.s);
    if (!r.color.isEmpty()) f.setForeground(QColor(r.color));
    if (heading) f.setProperty(QTextFormat::FontPixelSize, DocIO::headingSize(heading));
    return f;
}

void insertPara(QTextCursor &c, const Para &p, bool newBlock, QTextList *&list, int &listKind, int &listLevel)
{
    QTextBlockFormat bf;
    static const Qt::Alignment al[] = { Qt::AlignLeft, Qt::AlignHCenter, Qt::AlignRight, Qt::AlignJustify };
    bf.setAlignment(al[qBound(0, p.align, 3)]);
    if (p.heading) { bf.setProperty(HeadingProperty, p.heading); bf.setTopMargin(10); bf.setBottomMargin(4); }
    else bf.setBottomMargin(6);
    QTextCharFormat base = charFormat(Run(), p.heading);
    if (newBlock) c.insertBlock(bf, base); else { c.setBlockFormat(bf); c.setBlockCharFormat(base); }
    if (p.list) {
        if (list && listKind == p.list && listLevel == p.level) list->add(c.block());
        else {
            QTextListFormat lf;
            lf.setStyle(p.list == 1 ? (p.level % 2 ? QTextListFormat::ListCircle : QTextListFormat::ListDisc)
                                    : (p.level % 2 ? QTextListFormat::ListLowerAlpha : QTextListFormat::ListDecimal));
            lf.setIndent(p.level + 1);
            list = c.createList(lf);
            listKind = p.list; listLevel = p.level;
        }
    } else list = 0;
    for (int k = 0; k < p.runs.size(); k++) {
        QString t = p.runs[k].text;
        t.replace('\n', QChar(QChar::LineSeparator));
        c.insertText(t, charFormat(p.runs[k], p.heading));
    }
}

Para paraFromBlock(const QTextBlock &b)
{
    Para p;
    const QTextBlockFormat bf = b.blockFormat();
    p.heading = bf.property(HeadingProperty).toInt();
    const Qt::Alignment a = bf.alignment() & Qt::AlignHorizontal_Mask;
    p.align = (a & Qt::AlignHCenter) ? 1 : (a & Qt::AlignRight) ? 2 : (a & Qt::AlignJustify) ? 3 : 0;
    if (QTextList *l = b.textList()) {
        const QTextListFormat::Style s = l->format().style();
        p.list = (s == QTextListFormat::ListDisc || s == QTextListFormat::ListCircle || s == QTextListFormat::ListSquare) ? 1 : 2;
        p.level = qMax(0, l->format().indent() - 1);
    }
    for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        if (!f.isValid()) continue;
        const QTextCharFormat cf = f.charFormat();
        Run r;
        r.b = cf.fontWeight() >= QFont::DemiBold;
        r.i = cf.fontItalic(); r.u = cf.fontUnderline(); r.s = cf.fontStrikeOut();
        if (cf.hasProperty(QTextFormat::ForegroundBrush)) {
            const QColor col = cf.foreground().color();
            if (col.isValid() && col != Qt::black && col.alpha() > 0) r.color = col.name();
        }
        QString t = f.text();
        t.replace(QChar(QChar::LineSeparator), '\n');
        t.replace(QChar(0x2029), '\n');
        t.remove(QChar(QChar::ObjectReplacementCharacter));
        appendRun(p, r, t);
    }
    return p;
}
} // namespace

void DocIO::setBaseSize(int px) { g_base = px; }
int DocIO::headingSize(int level) { return level == 1 ? g_base * 16 / 10 : level == 2 ? g_base * 13 / 10 : level == 3 ? g_base * 11 / 10 : g_base; }

void DocIO::toDocument(QTextDocument *doc, const DocContent &content)
{
    doc->clear();
    QTextCursor c(doc);
    c.beginEditBlock();
    bool newBlock = false;
    QTextList *list = 0;
    int listKind = 0, listLevel = 0;
    for (int k = 0; k < content.blocks.size(); k++) {
        const Block &b = content.blocks[k];
        if (!b.isTable) { insertPara(c, b.para, newBlock, list, listKind, listLevel); newBlock = true; continue; }
        list = 0;
        int cols = 0;
        for (int r = 0; r < b.rows.size(); r++) cols = qMax(cols, b.rows[r].size());
        if (!cols || b.rows.isEmpty()) continue;
        if (newBlock) c.insertBlock(QTextBlockFormat(), QTextCharFormat());
        QTextTableFormat tf;
        tf.setBorder(1); tf.setCellPadding(4); tf.setCellSpacing(0);
        tf.setBorderBrush(QBrush(QColor("#b8bcc8")));
        tf.setWidth(QTextLength(QTextLength::PercentageLength, 100));
        QTextTable *t = c.insertTable(b.rows.size(), cols, tf);
        for (int r = 0; r < b.rows.size(); r++)
            for (int cc = 0; cc < b.rows[r].size() && cc < cols; cc++) {
                QTextCursor cellCursor = t->cellAt(r, cc).firstCursorPosition();
                QTextList *cl = 0; int ck = 0, cv = 0;
                const Cell &cell = b.rows[r][cc];
                for (int p = 0; p < cell.size(); p++) insertPara(cellCursor, cell[p], p > 0, cl, ck, cv);
            }
        c.movePosition(QTextCursor::End);
        newBlock = false;          // the empty block after the table takes the next paragraph
    }
    c.endEditBlock();
    doc->setModified(false);
    doc->clearUndoRedoStacks();
}

DocContent DocIO::fromDocument(QTextDocument *doc)
{
    DocContent out;
    QTextFrame *root = doc->rootFrame();
    for (QTextFrame::iterator it = root->begin(); !it.atEnd(); ++it) {
        if (QTextFrame *f = it.currentFrame()) {
            QTextTable *t = qobject_cast<QTextTable *>(f);
            if (!t) continue;
            Block b; b.isTable = true;
            for (int r = 0; r < t->rows(); r++) {
                QList<Cell> row;
                for (int c = 0; c < t->columns(); c++) {
                    Cell cell;
                    const QTextTableCell tc = t->cellAt(r, c);
                    QTextBlock blk = tc.firstCursorPosition().block();
                    const QTextBlock last = tc.lastCursorPosition().block();
                    while (blk.isValid()) {
                        cell << paraFromBlock(blk);
                        if (blk == last) break;
                        blk = blk.next();
                    }
                    row << cell;
                }
                b.rows << row;
            }
            out.blocks << b;
        } else {
            Block b; b.para = paraFromBlock(it.currentBlock());
            out.blocks << b;
        }
    }
    // Qt needs a paragraph on each side of a table; drop the empty ones it added.
    for (int k = out.blocks.size() - 1; k > 0; k--)
        if (out.blocks[k].isTable && !out.blocks[k - 1].isTable && out.blocks[k - 1].para.runs.isEmpty() && !out.blocks[k - 1].para.list && !out.blocks[k - 1].para.heading)
            out.blocks.removeAt(k - 1);
    // Drop the trailing empty paragraph Qt keeps after a table.
    while (out.blocks.size() > 1 && !out.blocks.last().isTable && out.blocks.last().para.runs.isEmpty()
           && !out.blocks.last().para.list && out.blocks[out.blocks.size() - 2].isTable)
        out.blocks.removeLast();
    return out;
}

DocContent DocIO::fromPlainText(const QString &text)
{
    DocContent d;
    const QStringList lines = text.split('\n');
    for (int k = 0; k < lines.size(); k++) {
        Block b;
        Run r; r.text = lines[k];
        if (!r.text.isEmpty()) b.para.runs << r;
        d.blocks << b;
    }
    return d;
}

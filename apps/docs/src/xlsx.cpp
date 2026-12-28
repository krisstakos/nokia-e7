#include "xlsx.h"
#include <QDir>
#include <QDomDocument>
#include <QRegExp>
#include <QHash>
#include <QXmlStreamReader>

namespace {
QString partPath(const QString &target)
{
    const QString path = QDir::cleanPath(target.startsWith('/') ? target.mid(1) : "xl/" + target);
    return path.startsWith("../") || path == ".." ? QString() : path;
}

QString cellText(QXmlStreamReader &xml)
{
    QString text;
    while (xml.readNextStartElement()) {
        if (xml.name() == "t") text += xml.readElementText();
        else if (xml.name() == "r") {
            while (xml.readNextStartElement()) {
                if (xml.name() == "t") text += xml.readElementText();
                else xml.skipCurrentElement();
            }
        }
        else xml.skipCurrentElement();
    }
    return text;
}

int columnOf(const QString &ref, int next)
{
    if (ref.isEmpty()) return next;
    int col = 0;
    for (int i = 0; i < ref.size() && ref[i] >= 'A' && ref[i] <= 'Z'; ++i) {
        col = col * 26 + ref[i].unicode() - 'A' + 1;
        if (col > 16384) return -1;
    }
    return col - 1;
}
}

bool Workbook::open(const QString &path)
{
    if (!m_zip.open(path)) return false;
    QHash<QString, QString> parts;
    QString shared;
    QXmlStreamReader rels(m_zip.file("xl/_rels/workbook.xml.rels"));
    while (!rels.atEnd()) {
        rels.readNext();
        if (!rels.isStartElement() || rels.name() != "Relationship") continue;
        const QXmlStreamAttributes a = rels.attributes();
        if (a.value("TargetMode") == "External") continue;
        const QString type = a.value("Type").toString();
        const QString part = partPath(a.value("Target").toString());
        if (type.endsWith("/worksheet")) parts.insert(a.value("Id").toString(), part);
        else if (type.endsWith("/sharedStrings")) shared = part;
    }
    if (rels.hasError()) return false;
    QXmlStreamReader book(m_zip.file("xl/workbook.xml"));
    while (!book.atEnd()) {
        book.readNext();
        if (!book.isStartElement() || book.name() != "sheet") continue;
        const QXmlStreamAttributes a = book.attributes();
        QString id;
        for (int i = 0; i < a.size(); ++i) {
            if (a[i].name().toString() != "id") continue;
            id = a[i].value().toString();
            break;
        }
        const QString part = parts.value(id);
        if (!m_zip.contains(part)) continue;
        m_names << a.value("name").toString();
        m_paths << part;
    }
    if (book.hasError() || m_paths.isEmpty()) return false;
    if (shared.isEmpty()) shared = "xl/sharedStrings.xml";
    if (!m_zip.contains(shared)) return true;
    const QByteArray strings = m_zip.file(shared);
    if (strings.isEmpty()) return false;
    QXmlStreamReader xml(strings);
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == "si") m_strings << cellText(xml);
        if (m_strings.size() >= 50000) break;
    }
    return !xml.hasError();
}

QVariantMap Workbook::sheet(int index) const
{
    QVariantMap result;
    result["error"] = "Could not read this worksheet";
    if (index < 0 || index >= m_paths.size()) return result;
    QXmlStreamReader xml(m_zip.file(m_paths[index]));
    QVariantList rows;
    int rowNumber = 0, columns = 0, total = 0;
    bool limited = false, sheetData = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == "sheetData") sheetData = true;
        if (!xml.isStartElement() || xml.name() != "row" || !sheetData) continue;
        const int number = xml.attributes().value("r").toString().toInt();
        rowNumber = number > 0 ? number : rowNumber + 1;
        QVariantList cells;
        int next = 0;
        while (xml.readNextStartElement()) {
            if (xml.name() != "c") { xml.skipCurrentElement(); continue; }
            const QXmlStreamAttributes a = xml.attributes();
            const QString type = a.value("t").toString();
            const QString ref = a.value("r").toString();
            const int col = columnOf(ref, next);
            next = col + 1;
            QString value, formula;
            bool hasFormula = false;
            while (xml.readNextStartElement()) {
                if (xml.name() == "v") value = xml.readElementText();
                else if (xml.name() == "f") { hasFormula = true; formula = xml.readElementText(); }
                else if (xml.name() == "is") value = cellText(xml);
                else xml.skipCurrentElement();
            }
            if (type == "s") {
                bool ok = false;
                const int id = value.toInt(&ok);
                if (ok && id >= m_strings.size()) limited = true;
                value = ok ? m_strings.value(id) : QString();
            } else if (type == "b") {
                value = value == "1" ? "TRUE" : "FALSE";
            }
            if (value.isEmpty() && !formula.isEmpty()) value = "=" + formula;
            if (value.isEmpty() || col < 0) continue;
            if (total >= 12000) { limited = true; break; }
            QVariantMap cell;
            cell["col"] = col;
            cell["ref"] = ref;
            cell["editable"] = !ref.isEmpty() && !hasFormula && value.size() <= 4096;
            cell["text"] = value.left(4096);
            limited |= value.size() > 4096;
            cells << cell;
            columns = qMax(columns, col + 1);
            ++total;
        }
        if (!cells.isEmpty()) {
            QVariantMap row;
            row["number"] = rowNumber;
            row["cells"] = cells;
            rows << row;
        }
        if (rows.size() >= 3000 || total >= 12000) { limited = true; break; }
    }
    if (xml.hasError() || !sheetData) return result;
    result.clear();
    result["rows"] = rows;
    result["columns"] = columns;
    result["limited"] = limited;
    return result;
}

bool Workbook::saveCopy(const QString &path, const QVariantMap &edits) const
{
    const QRegExp number("[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?");
    QMap<QString, QByteArray> replacements;
    for (QVariantMap::const_iterator sheetEdit = edits.begin(); sheetEdit != edits.end(); ++sheetEdit) {
        bool ok = false;
        const int index = sheetEdit.key().toInt(&ok);
        if (!ok || index < 0 || index >= m_paths.size()) return false;
        const QVariantMap cells = sheetEdit.value().toMap();
        if (cells.isEmpty()) continue;
        QDomDocument sheet;
        // Preserve declarations used only by attributes such as mc:Ignorable.
        if (!sheet.setContent(m_zip.file(m_paths[index]), false)) return false;
        const QDomElement root = sheet.documentElement();
        const QString rootTag = root.tagName();
        const QString prefix = rootTag.left(rootTag.lastIndexOf(':') + 1);
        const QDomNodeList items = root.elementsByTagName(prefix + "c");
        int changed = 0;
        for (int i = 0; i < items.size(); ++i) {
            QDomElement cell = items.item(i).toElement();
            const QString ref = cell.attribute("r");
            if (!cells.contains(ref) || cell.parentNode().nodeName() != prefix + "row") continue;
            const QString value = cells.value(ref).toString();
            if (value.size() > 4096) return false;
            for (QDomNode node = cell.firstChild(); !node.isNull(); ) {
                const QDomNode next = node.nextSibling();
                const QString tag = node.nodeName();
                if (tag == prefix + "f") return false;
                if (tag == prefix + "v" || tag == prefix + "is") cell.removeChild(node);
                node = next;
            }
            const QString type = cell.attribute("t", "n");
            const bool numeric = type == "n" && number.exactMatch(value);
            const bool boolean = type == "b" && (value == "TRUE" || value == "FALSE");
            if (value.isEmpty()) {
                cell.removeAttribute("t");
            } else if (numeric || boolean) {
                if (numeric) cell.removeAttribute("t");
                QDomElement node = sheet.createElement(prefix + "v");
                node.appendChild(sheet.createTextNode(boolean ? (value == "TRUE" ? "1" : "0") : value));
                cell.insertBefore(node, cell.firstChild());
            } else {
                cell.setAttribute("t", "inlineStr");
                QDomElement node = sheet.createElement(prefix + "is");
                QDomElement text = sheet.createElement(prefix + "t");
                text.setAttribute("xml:space", "preserve");
                text.appendChild(sheet.createTextNode(value));
                node.appendChild(text);
                cell.insertBefore(node, cell.firstChild());
            }
            ++changed;
        }
        if (changed != cells.size()) return false;
        replacements.insert(m_paths[index], sheet.toByteArray(0));
    }
    return m_zip.saveReplacing(path, replacements);
}

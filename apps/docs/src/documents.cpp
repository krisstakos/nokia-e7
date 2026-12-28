#include "documents.h"
#include "docio.h"
#include "pdf.h"
#include "xlsx.h"
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QDateTime>
#include <QTextDocument>
#include <QTextCursor>
#include <QTextBlock>
#include <QTextList>
#include <QTimer>
#include <QMutexLocker>

static const char *const kExts[] = { "pdf", "docx", "odt", "txt", "xlsx", 0 };

Documents::Documents(QObject *parent) : QObject(parent), m_nextId(1), m_pdfImages(6 * 1024 * 1024), m_workbook(0)
{
    m_watcher = new Job(this);
    m_searcher = new Job(this);
    m_searcher->mode = 1;
    connect(m_watcher, SIGNAL(finished()), this, SLOT(scanDone()));
    connect(m_searcher, SIGNAL(finished()), this, SLOT(searchDone()));
}

Documents::~Documents()
{
    m_watcher->wait();
    m_searcher->wait();
    qDeleteAll(m_pdfs);
    closeWorkbook();
}

QVariantList Documents::roots() const
{
    QVariantList out;
    QVariantMap m;
#ifdef Q_OS_SYMBIAN
    const char *paths[][2] = { { "E:/", "Mass memory" }, { "F:/", "Memory card" }, { "C:/Data/", "Phone memory" } };
    for (int i = 0; i < 3; i++) {
        if (!QDir(paths[i][0]).exists()) continue;
        m["name"] = paths[i][1]; m["path"] = paths[i][0];
        out << m;
    }
#else
    m["name"] = "Mass memory"; m["path"] = QDir::currentPath() + "/E";
    out << m;
#endif
    return out;
}

QString Documents::documentsFolder() const
{
#ifdef Q_OS_SYMBIAN
    const QString d = "E:/Documents";
#else
    const QString d = QDir::currentPath() + "/E/Documents";
#endif
    QDir().mkpath(d);
    return d;
}

QString Documents::typeOf(const QString &path) const
{
    const QString s = QFileInfo(path).suffix().toLower();
    for (int k = 0; kExts[k]; k++) if (s == kExts[k]) return s;
    return QString();
}

QVariantMap Documents::fileEntry(const QString &path)
{
    QFileInfo fi(path);
    QVariantMap m;
    m["path"] = fi.absoluteFilePath();
    m["name"] = fi.completeBaseName();
    m["file"] = fi.fileName();
    m["type"] = fi.suffix().toLower();
    m["size"] = double(fi.size());
    m["modified"] = double(fi.lastModified().toMSecsSinceEpoch());
    m["folder"] = fi.absoluteDir().dirName();
    m["dir"] = fi.absolutePath();
    m["isDir"] = fi.isDir();
    return m;
}

static QVariantList doScan(QStringList roots)
{
    QVariantList out;
    QStringList filters;
    for (int k = 0; kExts[k]; k++) filters << QString("*.") + kExts[k];
    for (int r = 0; r < roots.size(); r++) {
        QStringList dirs; dirs << roots[r];
        int seen = 0;
        while (!dirs.isEmpty() && seen < 20000 && out.size() < 3000) {
            const QString d = dirs.takeFirst();
            QDir dir(d);
            const QFileInfoList subs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
            for (int k = 0; k < subs.size(); k++) {
                const QString n = subs[k].fileName().toLower();
                if (n.startsWith('.') || n == "private" || n == "sys" || n == "resource" || n == "system" || n == "cities" || n == "videos"
                    || n == "images" || n == "music" || n == "sounds" || n == "nokia" || n == "predic" || n == "cache") continue;
                dirs << subs[k].absoluteFilePath();
            }
            const QFileInfoList files = dir.entryInfoList(filters, QDir::Files);
            seen += subs.size() + files.size();
            for (int k = 0; k < files.size(); k++) out << Documents::fileEntry(files[k].absoluteFilePath());
        }
    }
    return out;
}

void Documents::scan()
{
    if (m_watcher->isRunning()) return;
    QStringList r;
    const QVariantList rs = roots();
    for (int k = 0; k < rs.size(); k++) r << rs[k].toMap()["path"].toString();
    m_watcher->paths = r;
    m_watcher->start(QThread::LowPriority);
    emit scanningChanged();
}

void Documents::scanDone()
{
    m_all = m_watcher->result;
    emit scanned();
    emit scanningChanged();
}

// ---- search inside documents ------------------------------------------------------------
namespace {
QMutex g_textLock;
QHash<QString, QPair<qint64, QStringList> > g_texts;      // path -> (mtime, text per page/section)

QStringList textOf(const QString &path)
{
    const QFileInfo fi(path);
    const qint64 stamp = fi.lastModified().toMSecsSinceEpoch() ^ fi.size();
    {
        QMutexLocker l(&g_textLock);
        if (g_texts.contains(path) && g_texts[path].first == stamp) return g_texts[path].second;
    }
    QStringList pages;
    const QString type = fi.suffix().toLower();
    if (type == "txt") {
        QString codec, err; bool crlf;
        if (fi.size() < 8 * 1024 * 1024) pages << DocIO::readText(path, &codec, &crlf, &err);
    } else if (type == "docx" || type == "odt") {
        const DocContent c = type == "docx" ? DocIO::readDocx(path) : DocIO::readOdt(path);
        QString t;
        for (int k = 0; k < c.blocks.size(); k++) {
            const Block &b = c.blocks[k];
            if (!b.isTable) { t += b.para.plain() + "\n"; continue; }
            for (int r = 0; r < b.rows.size(); r++)
                for (int cc = 0; cc < b.rows[r].size(); cc++)
                    for (int p = 0; p < b.rows[r][cc].size(); p++) t += b.rows[r][cc][p].plain() + "\n";
        }
        pages << t;
    } else if (type == "pdf" && fi.size() < 40 * 1024 * 1024) {
        PdfDocument d;
        if (d.load(path)) for (int p = 0; p < d.pageCount() && p < 300; p++) pages << d.pageText(p);
    }
    QMutexLocker l(&g_textLock);
    g_texts[path] = qMakePair(stamp, pages);
    return pages;
}

QVariantList doSearch(QStringList paths, QString text)
{
    QVariantList out;
    for (int k = 0; k < paths.size(); k++) {
        const QStringList pages = textOf(paths[k]);
        int total = 0, firstPage = -1;
        QString snippet;
        for (int p = 0; p < pages.size(); p++) {
            const int at = pages[p].indexOf(text, 0, Qt::CaseInsensitive);
            if (at < 0) continue;
            total += pages[p].count(text, Qt::CaseInsensitive);
            if (firstPage < 0) {
                firstPage = p;
                const int from = qMax(0, at - 36);
                snippet = (from > 0 ? QString::fromUtf8("…") : QString()) + pages[p].mid(from, text.size() + 80).simplified();
            }
        }
        if (!total) continue;
        QVariantMap m = Documents::fileEntry(paths[k]);
        m["count"] = total; m["page"] = firstPage; m["snippet"] = snippet;
        out << m;
    }
    return out;
}
}

void Job::run() { result = mode == 0 ? doScan(paths) : doSearch(paths, text); }

void Documents::searchContent(const QString &text)
{
    if (m_searcher->isRunning()) { m_pendingSearch = text; return; }
    m_pendingSearch = QString();
    if (text.trimmed().size() < 2) { m_results.clear(); emit searchChanged(); return; }
    QStringList paths;
    for (int k = 0; k < m_all.size(); k++) paths << m_all[k].toMap()["path"].toString();
    m_searcher->paths = paths;
    m_searcher->text = text.trimmed();
    m_searcher->start(QThread::LowPriority);
    emit searchChanged();
}

void Documents::searchDone()
{
    m_results = m_searcher->result;
    emit searchChanged();
    if (!m_pendingSearch.isNull()) { const QString t = m_pendingSearch; m_pendingSearch = QString(); searchContent(t); }
}

QVariantList Documents::listDir(const QString &path) const
{
    QVariantList out;
    QDir d(path);
    QStringList filters;
    for (int k = 0; kExts[k]; k++) filters << QString("*.") + kExts[k];
    const QFileInfoList dirs = d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
    for (int k = 0; k < dirs.size(); k++) {
        const QString n = dirs[k].fileName().toLower();
        if (n.startsWith('.') || n == "private" || n == "sys" || n == "resource") continue;
        QVariantMap m = fileEntry(dirs[k].absoluteFilePath());
        m["name"] = dirs[k].fileName();
        m["count"] = QDir(dirs[k].absoluteFilePath()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size();
        out << m;
    }
    const QFileInfoList files = d.entryInfoList(filters, QDir::Files, QDir::Name | QDir::IgnoreCase);
    for (int k = 0; k < files.size(); k++) out << fileEntry(files[k].absoluteFilePath());
    return out;
}

QVariantMap Documents::info(const QString &path) const { return fileEntry(path); }
bool Documents::exists(const QString &path) const { return !path.isEmpty() && QFileInfo(path).exists(); }

QString Documents::parentOf(const QString &path) const
{
    const QVariantList r = roots();
    for (int i = 0; i < r.size(); i++)
        if (QDir(r[i].toMap()["path"].toString()) == QDir(path)) return QString();
    QDir d(path);
    return d.cdUp() ? d.absolutePath() : QString();
}

QString Documents::displayName(const QString &path) const
{
    const QVariantList r = roots();
    for (int i = 0; i < r.size(); i++)
        if (QDir(r[i].toMap()["path"].toString()) == QDir(path)) return r[i].toMap()["name"].toString();
    return QDir(path).dirName();
}

bool Documents::remove(const QString &path)
{
    const bool ok = QFile::remove(path);
    for (int k = 0; k < m_all.size(); k++) if (m_all[k].toMap()["path"] == path) { m_all.removeAt(k); emit scanned(); break; }
    return ok;
}

QString Documents::rename(const QString &path, const QString &newBase)
{
    QFileInfo fi(path);
    const QString base = newBase.trimmed();
    if (base.isEmpty() || base.contains('/') || base.contains('\\')) return QString();
    const QString to = fi.absolutePath() + "/" + base + "." + fi.suffix();
    if (QFileInfo(to).exists() || !QFile::rename(path, to)) return QString();
    return to;
}

QString Documents::uniquePath(const QString &dir, const QString &base, const QString &ext) const
{
    QString b = base.trimmed();
    b.replace(QRegExp("[\\\\/:*?\"<>|]"), "-");
    if (b.isEmpty()) b = "Untitled";
    QString p = dir + "/" + b + "." + ext;
    for (int n = 2; QFileInfo(p).exists() && n < 1000; n++) p = QString("%1/%2 (%3).%4").arg(dir, b).arg(n).arg(ext);
    return p;
}

QStringList Documents::openWorkbook(const QString &path)
{
    closeWorkbook();
    m_workbook = new Workbook;
    if (m_workbook->open(path)) return m_workbook->names();
    closeWorkbook();
    return QStringList();
}

QVariantMap Documents::worksheet(int index) const
{
    return m_workbook ? m_workbook->sheet(index) : QVariantMap();
}

QString Documents::saveWorkbookCopy(const QString &original, const QVariantMap &edits) const
{
    if (!m_workbook) return QString();
    const QFileInfo file(original);
    const QString target = uniquePath(file.absolutePath(), file.completeBaseName() + " (edited)", "xlsx");
    return m_workbook->saveCopy(target, edits) ? target : QString();
}

void Documents::closeWorkbook()
{
    delete m_workbook;
    m_workbook = 0;
}

// ---- PDF -------------------------------------------------------------------------------
int Documents::openPdf(const QString &path)
{
    PdfDocument *d = new PdfDocument;
    if (!d->load(path)) {
        m_pdfError = d->encrypted() ? "This PDF is password-protected. Open it with the phone's own PDF reader." : d->error();
        delete d;
        return 0;
    }
    QMutexLocker l(&m_lock);
    const int id = m_nextId++;
    m_pdfs[id] = d;
    return id;
}

void Documents::closePdf(int id)
{
    QMutexLocker l(&m_lock);
    delete m_pdfs.take(id);
    m_pdfImages.clear();
}

int Documents::pdfPages(int id) { QMutexLocker l(&m_lock); PdfDocument *d = m_pdfs.value(id); return d ? d->pageCount() : 0; }

QVariantList Documents::pdfAspects(int id)
{
    QMutexLocker lock(&m_lock);
    QVariantList aspects;
    PdfDocument *d = m_pdfs.value(id);
    if (!d) return aspects;
    for (int page = 0; page < d->pageCount(); ++page) {
        const QSizeF size = d->pageSize(page);
        aspects << size.height() / qMax(qreal(1), size.width());
    }
    return aspects;
}

QString Documents::pdfTitle(int id) { QMutexLocker l(&m_lock); PdfDocument *d = m_pdfs.value(id); return d ? d->title() : QString(); }

QString Documents::pdfHtml(int id, int page)
{
    QMutexLocker l(&m_lock);
    PdfDocument *d = m_pdfs.value(id);
    if (!d) return QString();
    const QList<QPair<QString, int> > ps = d->paragraphs(page);
    QString h;
    for (int k = 0; k < ps.size(); k++) {
        const QString t = Qt::escape(ps[k].first);
        if (ps[k].second == 1) h += "<h2>" + t + "</h2>";
        else if (ps[k].second == 2) h += "<h3>" + t + "</h3>";
        else h += "<p>" + t + "</p>";
    }
    return h;
}

QVariantList Documents::pdfSearch(int id, const QString &text)
{
    QMutexLocker l(&m_lock);
    QVariantList out;
    PdfDocument *d = m_pdfs.value(id);
    if (!d || text.trimmed().isEmpty()) return out;
    for (int p = 0; p < d->pageCount(); p++) {
        const QString t = d->pageText(p);
        const int n = t.count(text, Qt::CaseInsensitive);
        if (n) { QVariantMap m; m["page"] = p; m["count"] = n;
                 const int at = t.indexOf(text, 0, Qt::CaseInsensitive);
                 m["snippet"] = t.mid(qMax(0, at - 30), 90).simplified();
                 out << m; }
    }
    return out;
}

QImage Documents::renderPdf(int id, int page, int width)
{
    QMutexLocker l(&m_lock);
    PdfDocument *d = m_pdfs.value(id);
    if (!d) return QImage();
    const QString key = QString("%1/%2/%3").arg(id).arg(page).arg(width);
    if (QImage *cached = m_pdfImages.object(key)) return *cached;
    const QImage image = d->render(page, width);
    if (!image.isNull()) m_pdfImages.insert(key, new QImage(image), image.byteCount());
    return image;
}

QImage PdfImageProvider::requestImage(const QString &id, QSize *size, const QSize &)
{
    const QStringList p = id.split('/');
    QImage img;
    if (p.size() >= 3) img = m_docs->renderPdf(p[0].toInt(), p[1].toInt(), p[2].toInt());
    if (img.isNull()) { img = QImage(8, 8, QImage::Format_RGB32); img.fill(0xffffffff); }
    if (size) *size = img.size();
    return img;
}

// ======================================================================================
// DocEditor
// ======================================================================================
static const int HeadingProperty = QTextFormat::UserProperty + 1;

DocEditor::DocEditor(QObject *parent)
    : QObject(parent), m_crlf(false), m_lossy(false), m_bold(false), m_italic(false), m_underline(false), m_strike(false),
      m_heading(0), m_list(0), m_align(0), m_base(18), m_fixBlock(-1), m_loading(false)
{
}

void DocEditor::setBaseSize(int px) { m_base = px; DocIO::setBaseSize(px); }

QTextDocument *DocEditor::doc() const { return m_doc; }

void DocEditor::setTarget(QObject *t)
{
    if (m_target == t) return;
    if (m_doc) m_doc->disconnect(this);
    m_target = t;
    m_doc = t ? t->findChild<QTextDocument *>() : 0;
    if (m_doc) {
        connect(m_doc, SIGNAL(modificationChanged(bool)), this, SIGNAL(modifiedChanged()));
        connect(m_doc, SIGNAL(undoAvailable(bool)), this, SIGNAL(undoChanged()));
        connect(m_doc, SIGNAL(redoAvailable(bool)), this, SIGNAL(undoChanged()));
        connect(m_doc, SIGNAL(contentsChange(int,int,int)), this, SLOT(contentsChange(int,int,int)));
    } else qWarning("DocEditor: target has no text document");
    emit targetChanged();
}

bool DocEditor::modified() const { return m_doc && m_doc->isModified(); }
bool DocEditor::canUndo() const { return m_doc && m_doc->isUndoAvailable(); }
bool DocEditor::canRedo() const { return m_doc && m_doc->isRedoAvailable(); }
void DocEditor::undo() { if (m_doc) { m_doc->undo(); refresh(); } }
void DocEditor::redo() { if (m_doc) { m_doc->redo(); refresh(); } }
void DocEditor::markSaved() { if (m_doc) m_doc->setModified(false); }

bool DocEditor::load(const QString &path)
{
    if (!m_doc) { setErr("Editor isn't ready"); return false; }
    const QString type = QFileInfo(path).suffix().toLower();
    m_type = type;
    m_path = path;
    m_warning.clear();
    m_codec.clear();
    m_lossy = false;
    emit pathChanged();          // lets QML switch the TextEdit between rich and plain first
    m_loading = true;
    QString err;
    if (type == "txt") {
        const QString text = DocIO::readText(path, &m_codec, &m_crlf, &err);
        if (!err.isEmpty()) { m_loading = false; setErr(err); return false; }
        m_doc->setPlainText(text);
    } else {
        DocContent c = type == "docx" ? DocIO::readDocx(path) : DocIO::readOdt(path);
        if (!c.error.isEmpty()) { m_loading = false; setErr(c.error); return false; }
        DocIO::setBaseSize(m_base);
        DocIO::toDocument(m_doc, c);
        m_lossy = c.lossy;
        if (c.lossy) m_warning = "Has " + c.dropped.join(", ") + " this app can't edit. Saving makes a copy.";
    }
    m_loading = false;
    m_fixBlock = -1;
    m_doc->setModified(false);
    m_doc->clearUndoRedoStacks();
    setErr(QString());
    emit pathChanged();
    emit modifiedChanged();
    emit undoChanged();
    refresh();
    // The TextEdit touches the document once more after a load; that isn't an edit.
    QTimer::singleShot(0, this, SLOT(settle()));
    return true;
}

void DocEditor::settle()
{
    if (!m_doc) return;
    m_doc->clearUndoRedoStacks();
    m_doc->setModified(false);
    emit undoChanged();
}

bool DocEditor::writeTo(const QString &path, const QString &type, QString *err)
{
    const QString original = (QFileInfo(m_path).suffix().toLower() == type && QFileInfo(m_path).exists()) ? m_path : QString();
    if (type == "txt") {
        const QString codec = m_type == "txt" && !m_codec.isEmpty() ? m_codec : QString("UTF-8");
        QString text = m_doc->toPlainText();
        text.replace(QChar(QChar::LineSeparator), '\n').replace(QChar(QChar::Nbsp), ' ');
        return DocIO::writeText(path, text, codec, m_type == "txt" && m_crlf, err);
    }
    const DocContent c = m_type == "txt" ? DocIO::fromPlainText(m_doc->toPlainText()) : DocIO::fromDocument(m_doc);
    return type == "docx" ? DocIO::writeDocx(path, c, original, err) : DocIO::writeOdt(path, c, original, err);
}

bool DocEditor::save()
{
    if (!m_doc || m_path.isEmpty()) return false;
    QString err, target = m_path;
    if (m_lossy) {
        // Keep the original with its pictures; write the edit next to it.
        QFileInfo fi(m_path);
        QString base = fi.completeBaseName() + " (edited)";
        target = fi.absolutePath() + "/" + base + "." + fi.suffix();
        for (int n = 2; QFileInfo(target).exists() && n < 1000; n++)
            target = QString("%1/%2 %3.%4").arg(fi.absolutePath(), base).arg(n).arg(fi.suffix());
    }
    if (!writeTo(target, m_type, &err)) { setErr(err); return false; }
    if (target != m_path) {
        m_path = target; m_lossy = false; m_warning.clear();
        emit pathChanged();
    }
    m_doc->setModified(false);
    setErr(QString());
    emit saved(m_path);
    return true;
}

QString DocEditor::saveAs(const QString &dir, const QString &base, const QString &type)
{
    if (!m_doc) return QString();
    QString b = base.trimmed();
    b.replace(QRegExp("[\\\\/:*?\"<>|]"), "-");
    if (b.isEmpty()) b = "Untitled";
    QString path = dir + "/" + b + "." + type;
    for (int n = 2; QFileInfo(path).exists() && path != m_path && n < 1000; n++) path = QString("%1/%2 (%3).%4").arg(dir, b).arg(n).arg(type);
    QString err;
    if (!writeTo(path, type, &err)) { setErr(err); return QString(); }
    load(path);
    emit saved(path);
    return path;
}

QString DocEditor::create(const QString &dir, const QString &base, const QString &type)
{
    QDir().mkpath(dir);
    QString b = base.trimmed();
    b.replace(QRegExp("[\\\\/:*?\"<>|]"), "-");
    if (b.isEmpty()) b = "Untitled";
    QString path = dir + "/" + b + "." + type;
    for (int n = 2; QFileInfo(path).exists() && n < 1000; n++) path = QString("%1/%2 (%3).%4").arg(dir, b).arg(n).arg(type);
    QString err;
    bool ok;
    if (type == "txt") ok = DocIO::writeText(path, QString(), "UTF-8", false, &err);
    else {
        DocContent c;
        Block t; t.para.heading = 1; Run r; r.text = b; t.para.runs << r;
        c.blocks << t << Block();
        ok = type == "docx" ? DocIO::writeDocx(path, c, QString(), &err) : DocIO::writeOdt(path, c, QString(), &err);
    }
    if (!ok) { setErr(err); return QString(); }
    load(path);
    return path;
}

bool DocEditor::range(int *start, int *end) const
{
    if (!m_target || !m_doc) return false;
    *start = m_target->property("selectionStart").toInt();
    *end = m_target->property("selectionEnd").toInt();
    if (*start == *end) {
        // No selection: the word under the cursor, like word processors do.
        QTextCursor c(m_doc);
        c.setPosition(m_target->property("cursorPosition").toInt());
        c.select(QTextCursor::WordUnderCursor);
        *start = c.selectionStart(); *end = c.selectionEnd();
    }
    return true;
}

void DocEditor::mergeFormat(const QTextCharFormat &f)
{
    int a, b;
    if (!rich() || !range(&a, &b) || a == b) return;
    QTextCursor c(m_doc);
    c.setPosition(a);
    c.setPosition(b, QTextCursor::KeepAnchor);
    c.mergeCharFormat(f);
    refresh();
}

void DocEditor::toggleBold() { QTextCharFormat f; f.setFontWeight(m_bold ? QFont::Normal : QFont::Bold); mergeFormat(f); }
void DocEditor::toggleItalic() { QTextCharFormat f; f.setFontItalic(!m_italic); mergeFormat(f); }
void DocEditor::toggleUnderline() { QTextCharFormat f; f.setFontUnderline(!m_underline); mergeFormat(f); }
void DocEditor::toggleStrike() { QTextCharFormat f; f.setFontStrikeOut(!m_strike); mergeFormat(f); }

void DocEditor::setHeading(int level)
{
    if (!rich() || !m_target || !m_doc) return;
    const int a = m_target->property("selectionStart").toInt(), b = m_target->property("selectionEnd").toInt();
    QTextCursor c(m_doc);
    c.beginEditBlock();
    QTextBlock blk = m_doc->findBlock(a);
    const QTextBlock last = m_doc->findBlock(b);
    while (blk.isValid()) {
        QTextCursor bc(blk);
        QTextBlockFormat bf = blk.blockFormat();
        if (level) { bf.setProperty(HeadingProperty, level); bf.setTopMargin(10); bf.setBottomMargin(4); }
        else { bf.clearProperty(HeadingProperty); bf.setTopMargin(0); bf.setBottomMargin(6); }
        bc.setBlockFormat(bf);
        if (level && blk.textList()) blk.textList()->remove(blk);
        QTextCharFormat cf;
        cf.setProperty(QTextFormat::FontPixelSize, DocIO::headingSize(level));
        cf.setFontWeight(level ? QFont::Bold : QFont::Normal);
        bc.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        bc.mergeCharFormat(cf);
        QTextCharFormat bcf = blk.charFormat(); bcf.merge(cf);
        QTextCursor(blk).setBlockCharFormat(bcf);
        if (blk == last) break;
        blk = blk.next();
    }
    c.endEditBlock();
    refresh();
}

void DocEditor::toggleList(int kind)
{
    if (!rich() || !m_target || !m_doc) return;
    const int a = m_target->property("selectionStart").toInt(), b = m_target->property("selectionEnd").toInt();
    QTextCursor c(m_doc);
    c.setPosition(a);
    c.setPosition(b, QTextCursor::KeepAnchor);
    c.beginEditBlock();
    QTextList *cur = c.currentList();
    const bool isKind = cur && ((kind == 1) == (cur->format().style() == QTextListFormat::ListDisc || cur->format().style() == QTextListFormat::ListCircle));
    if (isKind) {
        QTextBlock blk = m_doc->findBlock(a);
        const QTextBlock last = m_doc->findBlock(b);
        while (blk.isValid()) {
            if (QTextList *l = blk.textList()) {
                l->remove(blk);
                QTextBlockFormat bf = blk.blockFormat(); bf.setIndent(0);
                QTextCursor(blk).setBlockFormat(bf);
            }
            if (blk == last) break;
            blk = blk.next();
        }
    } else {
        QTextListFormat lf;
        lf.setStyle(kind == 1 ? QTextListFormat::ListDisc : QTextListFormat::ListDecimal);
        lf.setIndent(1);
        if (cur) cur->setFormat(lf);
        else c.createList(lf);
    }
    c.endEditBlock();
    refresh();
}

void DocEditor::setAlign(int al)
{
    if (!rich() || !m_target || !m_doc) return;
    const int a = m_target->property("selectionStart").toInt(), b = m_target->property("selectionEnd").toInt();
    QTextCursor c(m_doc);
    c.setPosition(a);
    c.setPosition(b, QTextCursor::KeepAnchor);
    QTextBlockFormat bf;
    static const Qt::Alignment al4[] = { Qt::AlignLeft, Qt::AlignHCenter, Qt::AlignRight, Qt::AlignJustify };
    bf.setAlignment(al4[qBound(0, al, 3)]);
    c.mergeBlockFormat(bf);
    refresh();
}

void DocEditor::refresh()
{
    if (!m_target || !m_doc) return;
    QTextCursor c(m_doc);
    const int pos = qBound(0, m_target->property("cursorPosition").toInt(), m_doc->characterCount() - 1);
    const int selEnd = m_target->property("selectionEnd").toInt(), selStart = m_target->property("selectionStart").toInt();
    c.setPosition(selStart != selEnd ? qMin(selStart + 1, m_doc->characterCount() - 1) : pos);
    QTextCharFormat f = c.charFormat();
    if (c.atBlockStart() && !c.atBlockEnd()) { QTextCursor n(c); n.movePosition(QTextCursor::NextCharacter); f = n.charFormat(); }
    const QTextBlock blk = c.block();
    m_heading = blk.blockFormat().property(HeadingProperty).toInt();
    m_bold = !m_heading && f.fontWeight() >= QFont::DemiBold;
    m_italic = f.fontItalic(); m_underline = f.fontUnderline(); m_strike = f.fontStrikeOut();
    m_list = 0;
    if (QTextList *l = blk.textList()) {
        const QTextListFormat::Style s = l->format().style();
        m_list = (s == QTextListFormat::ListDisc || s == QTextListFormat::ListCircle || s == QTextListFormat::ListSquare) ? 1 : 2;
    }
    const Qt::Alignment a = blk.blockFormat().alignment() & Qt::AlignHorizontal_Mask;
    m_align = (a & Qt::AlignHCenter) ? 1 : (a & Qt::AlignRight) ? 2 : (a & Qt::AlignJustify) ? 3 : 0;
    emit formatChanged();
}

void DocEditor::contentsChange(int pos, int removed, int added)
{
    if (m_loading || !rich() || removed != 0 || added != 1 || !m_doc) return;
    // Enter at the end of a heading: the next paragraph is body text.
    const QTextBlock b = m_doc->findBlock(pos + 1);
    if (b.isValid() && b.position() == pos + 1 && b.length() <= 1 && b.blockFormat().hasProperty(HeadingProperty)) {
        m_fixBlock = b.blockNumber();
        QTimer::singleShot(0, this, SLOT(fixNewBlock()));
    }
}

void DocEditor::fixNewBlock()
{
    if (!m_doc || m_fixBlock < 0) return;
    const QTextBlock b = m_doc->findBlockByNumber(m_fixBlock);
    m_fixBlock = -1;
    if (!b.isValid() || b.length() > 1) return;
    QTextCursor c(b);
    QTextBlockFormat bf = b.blockFormat();
    bf.clearProperty(HeadingProperty); bf.setTopMargin(0); bf.setBottomMargin(6);
    c.joinPreviousEditBlock();
    c.setBlockFormat(bf);
    QTextCharFormat cf;
    cf.setFontWeight(QFont::Normal);
    cf.setProperty(QTextFormat::FontPixelSize, m_base);
    c.setBlockCharFormat(cf);
    c.endEditBlock();
    refresh();
}

QVariantList DocEditor::find(const QString &text, int from, bool backwards)
{
    QVariantList out;
    if (!m_doc || text.isEmpty()) return out;
    QTextDocument::FindFlags fl = backwards ? QTextDocument::FindBackward : QTextDocument::FindFlags(0);
    QTextCursor c = m_doc->find(text, from, fl);
    if (c.isNull()) c = m_doc->find(text, backwards ? m_doc->characterCount() - 1 : 0, fl);    // wrap
    if (c.isNull()) return out;
    out << c.selectionStart() << c.selectionEnd();
    return out;
}

int DocEditor::wordCount() const
{
    if (!m_doc) return 0;
    return m_doc->toPlainText().split(QRegExp("\\s+"), QString::SkipEmptyParts).size();
}


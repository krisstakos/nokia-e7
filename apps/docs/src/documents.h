#ifndef DOCUMENTS_H
#define DOCUMENTS_H

#include <QObject>
#include <QVariant>
#include <QHash>
#include <QCache>
#include <QMutex>
#include <QPointer>
#include <QThread>
#include <QDeclarativeImageProvider>
#include <QTextCharFormat>

class PdfDocument;
class Workbook;
class QTextDocument;

// Scans or searches off the UI thread (QtConcurrent isn't in the phone's Qt).
class Job : public QThread
{
public:
    int mode;                  // 0 scan, 1 search
    QStringList paths;
    QString text;
    QVariantList result;
    Job(QObject *parent) : QThread(parent), mode(0) {}
protected:
    void run();
};

// Files on the phone and open PDFs, for QML ("docs").
class Documents : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList roots READ roots CONSTANT)
    Q_PROPERTY(QString documentsFolder READ documentsFolder CONSTANT)
    Q_PROPERTY(QVariantList allFiles READ allFiles NOTIFY scanned)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(QVariantList searchResults READ searchResults NOTIFY searchChanged)
    Q_PROPERTY(bool searching READ searching NOTIFY searchChanged)
public:
    explicit Documents(QObject *parent = 0);
    ~Documents();
    QVariantList roots() const;
    QString documentsFolder() const;
    QVariantList allFiles() const { return m_all; }
    bool scanning() const { return m_watcher->isRunning(); }

    Q_INVOKABLE void scan();
    // Text inside every document (names are matched in QML).
    Q_INVOKABLE void searchContent(const QString &text);
    QVariantList searchResults() const { return m_results; }
    bool searching() const { return m_searcher->isRunning(); }
    Q_INVOKABLE QVariantList listDir(const QString &path) const;
    Q_INVOKABLE QVariantMap info(const QString &path) const;
    Q_INVOKABLE QString parentOf(const QString &path) const;
    Q_INVOKABLE QString displayName(const QString &path) const;
    Q_INVOKABLE bool exists(const QString &path) const;
    Q_INVOKABLE bool remove(const QString &path);
    Q_INVOKABLE QString rename(const QString &path, const QString &newBase);
    Q_INVOKABLE QString uniquePath(const QString &dir, const QString &base, const QString &ext) const;
    Q_INVOKABLE QString typeOf(const QString &path) const;

    Q_INVOKABLE QStringList openWorkbook(const QString &path);
    Q_INVOKABLE QVariantMap worksheet(int index) const;
    Q_INVOKABLE void closeWorkbook();
    Q_INVOKABLE QString saveWorkbookCopy(const QString &original, const QVariantMap &edits) const;

    // PDF
    Q_INVOKABLE int openPdf(const QString &path);
    Q_INVOKABLE void closePdf(int id);
    Q_INVOKABLE QString pdfError() const { return m_pdfError; }
    Q_INVOKABLE int pdfPages(int id);
    Q_INVOKABLE QVariantList pdfAspects(int id);         // height / width
    Q_INVOKABLE QString pdfTitle(int id);
    Q_INVOKABLE QString pdfHtml(int id, int page);       // reading mode
    Q_INVOKABLE QVariantList pdfSearch(int id, const QString &text);

    QImage renderPdf(int id, int page, int width);
    static QVariantMap fileEntry(const QString &path);

signals:
    void scanned();
    void scanningChanged();
    void searchChanged();
private slots:
    void scanDone();
    void searchDone();
private:
    QVariantList m_all;
    Job *m_watcher;
    Job *m_searcher;
    QVariantList m_results;
    QString m_pendingSearch;
    QHash<int, PdfDocument *> m_pdfs;
    int m_nextId;
    QCache<QString, QImage> m_pdfImages;
    Workbook *m_workbook;
    QString m_pdfError;
    QMutex m_lock;
};

class PdfImageProvider : public QDeclarativeImageProvider
{
public:
    PdfImageProvider(Documents *d) : QDeclarativeImageProvider(Image), m_docs(d) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &requested);
private:
    Documents *m_docs;
};

// Binds to a QML TextEdit and gives it a word processor's commands and file IO.
class DocEditor : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject *target READ target WRITE setTarget NOTIFY targetChanged)
    Q_PROPERTY(QString path READ path NOTIFY pathChanged)
    Q_PROPERTY(QString type READ type NOTIFY pathChanged)
    Q_PROPERTY(bool rich READ rich NOTIFY pathChanged)
    Q_PROPERTY(bool modified READ modified NOTIFY modifiedChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY undoChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY undoChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(QString warning READ warning NOTIFY pathChanged)
    Q_PROPERTY(QString encoding READ encoding NOTIFY pathChanged)
    Q_PROPERTY(bool bold READ bold NOTIFY formatChanged)
    Q_PROPERTY(bool italic READ italic NOTIFY formatChanged)
    Q_PROPERTY(bool underline READ underline NOTIFY formatChanged)
    Q_PROPERTY(bool strike READ strike NOTIFY formatChanged)
    Q_PROPERTY(int heading READ heading NOTIFY formatChanged)
    Q_PROPERTY(int list READ list NOTIFY formatChanged)
    Q_PROPERTY(int align READ align NOTIFY formatChanged)
    Q_PROPERTY(int baseSize READ baseSize WRITE setBaseSize)
public:
    explicit DocEditor(QObject *parent = 0);
    QObject *target() const { return m_target; }
    void setTarget(QObject *t);
    QString path() const { return m_path; }
    QString type() const { return m_type; }
    bool rich() const { return m_type != "txt"; }
    bool modified() const;
    bool canUndo() const;
    bool canRedo() const;
    QString error() const { return m_error; }
    QString warning() const { return m_warning; }
    QString encoding() const { return m_codec; }
    bool bold() const { return m_bold; }
    bool italic() const { return m_italic; }
    bool underline() const { return m_underline; }
    bool strike() const { return m_strike; }
    int heading() const { return m_heading; }
    int list() const { return m_list; }
    int align() const { return m_align; }
    int baseSize() const { return m_base; }
    void setBaseSize(int px);

    Q_INVOKABLE bool load(const QString &path);
    Q_INVOKABLE bool save();
    Q_INVOKABLE QString saveAs(const QString &dir, const QString &base, const QString &type);
    Q_INVOKABLE QString create(const QString &dir, const QString &base, const QString &type);
    Q_INVOKABLE void refresh();                         // call when the cursor moves
    Q_INVOKABLE void toggleBold();
    Q_INVOKABLE void toggleItalic();
    Q_INVOKABLE void toggleUnderline();
    Q_INVOKABLE void toggleStrike();
    Q_INVOKABLE void setHeading(int level);
    Q_INVOKABLE void toggleList(int kind);
    Q_INVOKABLE void setAlign(int a);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE QVariantList find(const QString &text, int from, bool backwards);
    Q_INVOKABLE int wordCount() const;
    Q_INVOKABLE void markSaved();

signals:
    void targetChanged();
    void pathChanged();
    void modifiedChanged();
    void undoChanged();
    void errorChanged();
    void formatChanged();
    void saved(const QString &path);
private slots:
    void contentsChange(int pos, int removed, int added);
    void fixNewBlock();
    void settle();
private:
    QTextDocument *doc() const;
    bool range(int *start, int *end) const;
    void mergeFormat(const QTextCharFormat &f);
    void setErr(const QString &e) { m_error = e; emit errorChanged(); }
    bool writeTo(const QString &path, const QString &type, QString *err);

    QPointer<QObject> m_target;
    QPointer<QTextDocument> m_doc;
    QString m_path, m_type, m_error, m_warning, m_codec;
    bool m_crlf, m_lossy;
    bool m_bold, m_italic, m_underline, m_strike;
    int m_heading, m_list, m_align, m_base;
    int m_fixBlock;
    bool m_loading;
};

#endif

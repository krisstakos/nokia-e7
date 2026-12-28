#include "files.h"
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>

static QVariantMap entry(const QString &name, const QString &path, const QString &icon)
{
    QVariantMap m;
    m["name"] = name;
    m["path"] = path;
    m["icon"] = icon;
    return m;
}

QVariantList Files::roots() const
{
    QVariantList l;
#ifdef Q_OS_SYMBIAN
    // Where the browser and messaging apps put downloads.
    const char *dl[] = { "E:/Downloads", "C:/Data/Downloads", "E:/Download", "F:/Downloads", 0 };
    for (int i = 0; dl[i]; ++i)
        if (QDir(dl[i]).exists()) l << entry(tr("Downloads (%1)").arg(QString(dl[i]).left(1)), dl[i], "download");
    if (QDir("E:/Torrents").exists()) l << entry(tr("Torrents"), "E:/Torrents", "folder");
    if (QDir("E:/").exists()) l << entry(tr("Mass memory (E:)"), "E:/", "drive");
    if (QDir("F:/").exists()) l << entry(tr("Memory card (F:)"), "F:/", "drive");
    l << entry(tr("Phone memory (C:)"), "C:/Data", "drive");
#else
    QString h = QDir::homePath();
    if (QDir(h + "/Downloads").exists()) l << entry(tr("Downloads"), h + "/Downloads", "download");
    l << entry(tr("Home"), h, "drive");
    l << entry(tr("Root"), "/", "drive");
#endif
    return l;
}

QVariantList Files::list(const QString &path, const QString &filter) const
{
    QVariantList dirs, files;
    QDir d(path);
    QFileInfoList all = d.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Readable,
                                        QDir::Name | QDir::IgnoreCase | QDir::DirsFirst);
    foreach (const QFileInfo &fi, all) {
        QString n = fi.fileName();
        if (n.startsWith('.')) continue;
#ifdef Q_OS_SYMBIAN
        if (fi.isDir() && (n.compare("private", Qt::CaseInsensitive) == 0 || n.compare("sys", Qt::CaseInsensitive) == 0
                           || n.compare("resource", Qt::CaseInsensitive) == 0 || n.compare("system", Qt::CaseInsensitive) == 0))
            continue;
#endif
        if (!fi.isDir()) {
            if (filter == "dirs") continue;
            if (filter == "torrent" && fi.suffix().compare("torrent", Qt::CaseInsensitive) != 0) continue;
        }
        QVariantMap m;
        m["name"] = n;
        m["path"] = fi.absoluteFilePath();
        m["dir"] = fi.isDir();
        m["size"] = double(fi.isDir() ? 0 : fi.size());
        (fi.isDir() ? dirs : files) << m;
    }
    return dirs + files;
}

bool Files::isRoot(const QString &path) const { return QDir(path).isRoot(); }

QString Files::parentOf(const QString &path) const
{
    QDir d(path);
    if (d.isRoot()) return path;
    d.cdUp();
    return d.absolutePath();
}

QString Files::nativePath(const QString &path) const { return QDir::toNativeSeparators(path); }

bool Files::makeDir(const QString &path) const { return QDir().mkpath(path); }

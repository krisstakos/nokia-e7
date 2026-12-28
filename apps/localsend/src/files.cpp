#include "files.h"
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
    if (QDir("E:/Images").exists()) l << entry(tr("Photos"), "E:/Images", "image");
    if (QDir("E:/Videos").exists()) l << entry(tr("Videos"), "E:/Videos", "video");
    if (QDir("E:/Music").exists()) l << entry(tr("Music"), "E:/Music", "audio");
    if (QDir("E:/LocalSend").exists()) l << entry(tr("Received"), "E:/LocalSend", "download");
    if (QDir("E:/").exists()) l << entry(tr("Mass memory (E:)"), "E:/", "drive");
    if (QDir("F:/").exists()) l << entry(tr("Memory card (F:)"), "F:/", "drive");
    l << entry(tr("Phone memory (C:)"), "C:/Data", "drive");
#else
    QString h = QDir::homePath();
    if (QDir(h + "/Pictures").exists()) l << entry(tr("Photos"), h + "/Pictures", "image");
    if (QDir(h + "/LocalSend").exists()) l << entry(tr("Received"), h + "/LocalSend", "download");
    l << entry(tr("Home"), h, "drive");
    l << entry(tr("Root"), "/", "drive");
#endif
    return l;
}

QString Files::kind(const QString &name) const
{
    QString e = QFileInfo(name).suffix().toLower();
    if (QString("jpg jpeg png gif bmp webp svg").split(' ').contains(e)) return "image";
    if (QString("mp4 3gp mkv avi mov wmv m4v flv").split(' ').contains(e)) return "video";
    if (QString("mp3 aac m4a wav ogg amr wma flac").split(' ').contains(e)) return "audio";
    if (QString("sis sisx apk jar exe deb").split(' ').contains(e)) return "app";
    if (QString("txt pdf doc docx xls xlsx ppt pptx odt csv html htm md").split(' ').contains(e)) return "doc";
    return "other";
}

QVariantList Files::list(const QString &path) const
{
    QVariantList dirs, files;
    QDir d(path);
    QFileInfoList all = d.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Readable,
                                        QDir::Name | QDir::IgnoreCase | QDir::DirsFirst);
    foreach (const QFileInfo &fi, all) {
        QString n = fi.fileName();
        if (n.startsWith('.')) continue;
#ifdef Q_OS_SYMBIAN
        // Data-caged and system folders: unreadable for us, or best left alone.
        if (fi.isDir() && (n.compare("private", Qt::CaseInsensitive) == 0 || n.compare("sys", Qt::CaseInsensitive) == 0
                           || n.compare("resource", Qt::CaseInsensitive) == 0 || n.compare("system", Qt::CaseInsensitive) == 0))
            continue;
#endif
        QVariantMap m;
        m["name"] = n;
        m["path"] = fi.absoluteFilePath();
        m["dir"] = fi.isDir();
        m["size"] = double(fi.isDir() ? 0 : fi.size());
        m["kind"] = fi.isDir() ? QString("folder") : kind(n);
        (fi.isDir() ? dirs : files) << m;
    }
    return dirs + files;
}

bool Files::isRoot(const QString &path) const
{
    return QDir(path).isRoot();
}

QString Files::parentOf(const QString &path) const
{
    QDir d(path);
    if (d.isRoot()) return path;
    d.cdUp();
    return d.absolutePath();
}

double Files::size(const QString &path) const
{
    return double(QFileInfo(path).size());
}

QString Files::nativePath(const QString &path) const
{
    return QDir::toNativeSeparators(path);
}

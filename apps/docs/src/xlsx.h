#ifndef XLSX_H
#define XLSX_H

#include <QVariant>
#include "zip.h"

class Workbook
{
public:
    bool open(const QString &path);
    QStringList names() const { return m_names; }
    QVariantMap sheet(int index) const;
    bool saveCopy(const QString &path, const QVariantMap &edits) const;
private:
    ZipReader m_zip;
    QStringList m_names;
    QStringList m_paths;
    QStringList m_strings;
};

#endif

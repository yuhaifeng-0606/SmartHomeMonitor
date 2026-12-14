#include "md5util.h"

#include <QCryptographicHash>

Md5Util::Md5Util() {}

QString Md5Util::md5(const QString& text)
{
    const QByteArray bytes = text.toUtf8();
    const QByteArray hash = QCryptographicHash::hash(bytes, QCryptographicHash::Md5);
    return QString::fromLatin1(hash.toHex());
}

bool Md5Util::verify(const QString& plain, const QString& storedMd5)
{
    if (storedMd5.isEmpty()) return false;
    // 忽略大小写比较（不同工具导出的十六进制可能大写）
    return (md5(plain).compare(storedMd5, Qt::CaseInsensitive) == 0);
}

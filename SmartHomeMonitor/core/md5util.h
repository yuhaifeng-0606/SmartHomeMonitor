#ifndef MD5UTIL_H
#define MD5UTIL_H

// ============================================================
//  Md5Util —— 口令 MD5
//
//  为什么用它：t_user.pwd_md5 存的是 MD5，库里**绝不存明文**。
//  QCryptographicHash 在 Qt5 里可用（Qt6 已移除 QTextCodec，本工程锁 Qt5）。
//
//  用法：
//      const QString hash = Md5Util::md5("123456");
//      // → e10adc3949ba59abbe56e057f20f883e
//      db->exec("INSERT INTO t_user(account,pwd_md5) VALUES(?,?)",
//               {account, Md5Util::md5(pwd)});
// ============================================================

#include <QString>

class Md5Util
{
public:
    // 返回 32 位小写十六进制串
    static QString md5(const QString& text);

    // 校验：把明文算一遍和库里存的比（忽略大小写）
    static bool verify(const QString& plain, const QString& storedMd5);

private:
    Md5Util();
};

#endif // MD5UTIL_H

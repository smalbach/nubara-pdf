#pragma once
#include <QByteArray>

namespace crypto {
QByteArray rc4(const QByteArray &key, const QByteArray &data);
/// AES-CBC over whole blocks, without padding. The key has 16 or 32 bytes.
QByteArray aesEncrypt(const QByteArray &key, const QByteArray &iv, const QByteArray &data);
QByteArray aesDecrypt(const QByteArray &key, const QByteArray &iv, const QByteArray &data);
/// PDF form: random IV first, then the data with PKCS#7 padding.
QByteArray aesSeal(const QByteArray &key, const QByteArray &data);
QByteArray aesOpen(const QByteArray &key, const QByteArray &data);
QByteArray random(int count);
}

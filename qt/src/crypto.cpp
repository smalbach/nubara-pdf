#include "crypto.h"
#include <QRandomGenerator>
#include <array>
#include <cstring>
#include <utility>

namespace crypto {

QByteArray random(int count)
{
    QByteArray r(count, 0);
    for (char &c : r)
        c = char(QRandomGenerator::system()->bounded(256));
    return r;
}

QByteArray rc4(const QByteArray &key, const QByteArray &data)
{
    if (key.isEmpty())
        return data;
    std::array<uchar, 256> s;
    for (int i = 0; i < 256; ++i)
        s[i] = uchar(i);
    for (int i = 0, j = 0; i < 256; ++i) {
        j = (j + s[i] + uchar(key[i % key.size()])) & 255;
        std::swap(s[i], s[j]);
    }
    QByteArray out = data;
    int a = 0, b = 0;
    for (char &c : out) {
        a = (a + 1) & 255;
        b = (b + s[a]) & 255;
        std::swap(s[a], s[b]);
        c = char(uchar(c) ^ s[(s[a] + s[b]) & 255]);
    }
    return out;
}

namespace {
uchar xtime(uchar x) { return uchar((x << 1) ^ ((x & 0x80) ? 0x1B : 0)); }

struct Tables {
    uchar sbox[256], inv[256], mul9[256], mul11[256], mul13[256], mul14[256];
    Tables()
    {
        uchar p = 1, q = 1;
        do {
            p = uchar(p ^ xtime(p));
            q ^= uchar(q << 1);
            q ^= uchar(q << 2);
            q ^= uchar(q << 4);
            if (q & 0x80)
                q ^= 0x09;
            auto rot = [&](int n) { return uchar((q << n) | (q >> (8 - n))); };
            sbox[p] = uchar(q ^ rot(1) ^ rot(2) ^ rot(3) ^ rot(4) ^ 0x63);
        } while (p != 1);
        sbox[0] = 0x63;
        for (int i = 0; i < 256; ++i) {
            inv[sbox[i]] = uchar(i);
            uchar x2 = xtime(uchar(i)), x4 = xtime(x2), x8 = xtime(x4);
            mul9[i] = uchar(x8 ^ i);
            mul11[i] = uchar(x8 ^ x2 ^ i);
            mul13[i] = uchar(x8 ^ x4 ^ i);
            mul14[i] = uchar(x8 ^ x4 ^ x2);
        }
    }
};
const Tables &tables()
{
    static const Tables t;
    return t;
}

struct Aes {
    uchar rk[240];
    int rounds;

    explicit Aes(const QByteArray &key)
    {
        const auto &T = tables();
        const int nk = int(key.size()) / 4;
        rounds = nk + 6;
        memcpy(rk, key.constData(), size_t(nk) * 4);
        uchar rcon = 1;
        for (int i = nk; i < 4 * (rounds + 1); ++i) {
            uchar t[4];
            memcpy(t, rk + 4 * (i - 1), 4);
            if (i % nk == 0) {
                uchar first = t[0];
                t[0] = uchar(T.sbox[t[1]] ^ rcon);
                t[1] = T.sbox[t[2]];
                t[2] = T.sbox[t[3]];
                t[3] = T.sbox[first];
                rcon = xtime(rcon);
            } else if (nk > 6 && i % nk == 4) {
                for (uchar &x : t)
                    x = T.sbox[x];
            }
            for (int k = 0; k < 4; ++k)
                rk[4 * i + k] = uchar(rk[4 * (i - nk) + k] ^ t[k]);
        }
    }
    void addKey(uchar *s, int r) const
    {
        for (int i = 0; i < 16; ++i)
            s[i] ^= rk[16 * r + i];
    }
    void encrypt(uchar *s) const
    {
        const auto &T = tables();
        addKey(s, 0);
        for (int r = 1; r <= rounds; ++r) {
            uchar t[16];
            for (int c = 0; c < 4; ++c)
                for (int k = 0; k < 4; ++k)
                    t[4 * c + k] = T.sbox[s[4 * ((c + k) % 4) + k]];
            if (r < rounds) {
                for (int c = 0; c < 4; ++c) {
                    uchar *a = t + 4 * c, all = uchar(a[0] ^ a[1] ^ a[2] ^ a[3]), first = a[0];
                    for (int k = 0; k < 4; ++k)
                        a[k] ^= uchar(all ^ xtime(uchar(a[k] ^ (k == 3 ? first : a[k + 1]))));
                }
            }
            memcpy(s, t, 16);
            addKey(s, r);
        }
    }
    void decrypt(uchar *s) const
    {
        const auto &T = tables();
        for (int r = rounds; r >= 1; --r) {
            addKey(s, r);
            if (r < rounds) {
                for (int c = 0; c < 4; ++c) {
                    uchar *a = s + 4 * c, b[4];
                    memcpy(b, a, 4);
                    for (int k = 0; k < 4; ++k)
                        a[k] = uchar(T.mul14[b[k]] ^ T.mul11[b[(k + 1) % 4]] ^ T.mul13[b[(k + 2) % 4]] ^ T.mul9[b[(k + 3) % 4]]);
                }
            }
            uchar t[16];
            for (int c = 0; c < 4; ++c)
                for (int k = 0; k < 4; ++k)
                    t[4 * ((c + k) % 4) + k] = T.inv[s[4 * c + k]];
            memcpy(s, t, 16);
        }
        addKey(s, 0);
    }
};
}

QByteArray aesEncrypt(const QByteArray &key, const QByteArray &iv, const QByteArray &data)
{
    const Aes aes(key);
    QByteArray out = data.left(data.size() / 16 * 16), prev = iv;
    auto *d = reinterpret_cast<uchar *>(out.data());
    for (qsizetype i = 0; i < out.size(); i += 16) {
        for (int k = 0; k < 16; ++k)
            d[i + k] ^= uchar(prev[k]);
        aes.encrypt(d + i);
        prev = out.mid(i, 16);
    }
    return out;
}

QByteArray aesDecrypt(const QByteArray &key, const QByteArray &iv, const QByteArray &data)
{
    const Aes aes(key);
    QByteArray out = data.left(data.size() / 16 * 16);
    auto *d = reinterpret_cast<uchar *>(out.data());
    for (qsizetype i = 0; i < out.size(); i += 16) {
        aes.decrypt(d + i);
        for (int k = 0; k < 16; ++k)
            d[i + k] ^= uchar(i == 0 ? iv[k] : data[i - 16 + k]);
    }
    return out;
}

QByteArray aesSeal(const QByteArray &key, const QByteArray &data)
{
    const QByteArray iv = random(16);
    const int pad = 16 - int(data.size() % 16);
    return iv + aesEncrypt(key, iv, data + QByteArray(pad, char(pad)));
}

QByteArray aesOpen(const QByteArray &key, const QByteArray &data)
{
    if (data.size() < 32)
        return {};
    QByteArray out = aesDecrypt(key, data.left(16), data.mid(16));
    const int pad = out.isEmpty() ? 0 : uchar(out.back());
    if (pad >= 1 && pad <= 16)
        out.chop(pad);
    return out;
}
}

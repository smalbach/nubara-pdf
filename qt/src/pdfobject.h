#pragma once
#include <QByteArray>
#include <QList>
#include <QMap>
#include <memory>
#include <optional>

namespace pdf {

class Obj;
using Array = QList<Obj>;
using Dict = QMap<QByteArray, Obj>;

/// A parsed PDF object. Containers are shared and never changed in place, so copies are cheap.
class Obj {
public:
    enum Type { Null, Bool, Int, Real, Name, String, ArrayT, DictT, Stream, Ref, Keyword };

    Obj() = default;
    static Obj boolean(bool b) { Obj o(Bool); o.m_int = b; return o; }
    static Obj integer(qint64 i) { Obj o(Int); o.m_int = i; return o; }
    static Obj real(double r) { Obj o(Real); o.m_real = r; return o; }
    static Obj name(const QByteArray &n) { Obj o(Name); o.m_bytes = n; return o; }
    static Obj string(const QByteArray &s) { Obj o(String); o.m_bytes = s; return o; }
    static Obj keyword(const QByteArray &k) { Obj o(Keyword); o.m_bytes = k; return o; }
    static Obj ref(int id) { Obj o(Ref); o.m_int = id; return o; }
    static Obj array(const Array &a) { Obj o(ArrayT); o.m_array = std::make_shared<const Array>(a); return o; }
    static Obj dict(const Dict &d) { Obj o(DictT); o.m_dict = std::make_shared<const Dict>(d); return o; }
    static Obj stream(const Dict &d, const QByteArray &raw) { Obj o(Stream); o.m_dict = std::make_shared<const Dict>(d); o.m_bytes = raw; return o; }

    Type type() const { return m_type; }
    bool isNull() const { return m_type == Null; }
    bool isString() const { return m_type == String; }
    bool isNumber() const { return m_type == Int || m_type == Real; }
    bool isArray() const { return m_type == ArrayT; }
    bool isDict() const { return m_type == DictT; }
    bool isStream() const { return m_type == Stream; }
    bool hasDict() const { return isDict() || isStream(); }
    bool isRef() const { return m_type == Ref; }
    bool isKeyword(const char *k) const { return m_type == Keyword && m_bytes == k; }

    double number(double def = 0) const { return m_type == Int ? double(m_int) : m_type == Real ? m_real : def; }
    int toInt(int def = 0) const;
    bool toBool(bool def = false) const { return m_type == Bool ? m_int != 0 : def; }
    int refId() const { return m_type == Ref ? int(m_int) : -1; }
    QByteArray nameValue() const { return m_type == Name ? m_bytes : QByteArray(); }
    /// Bytes of a string, name or keyword, or the raw data of a stream.
    const QByteArray &bytes() const { return m_bytes; }
    /// By value (implicitly shared), so it outlives a temporary object.
    Array items() const { return m_array ? *m_array : Array(); }
    /// The dictionary of a dict or of a stream.
    Dict entries() const { return m_dict ? *m_dict : Dict(); }
    Obj operator[](const char *key) const { return entries().value(key); }

private:
    explicit Obj(Type t) : m_type(t) {}
    Type m_type = Null;
    qint64 m_int = 0;
    double m_real = 0;
    QByteArray m_bytes;
    std::shared_ptr<const Array> m_array;
    std::shared_ptr<const Dict> m_dict;
};

inline bool isSpace(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\0'; }
inline bool isDelimiter(char c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }

/// Reads PDF objects and bare keywords. Used for files, content streams and CMaps.
class Lexer {
public:
    /// `N G R` only means a reference inside files, never in content streams.
    explicit Lexer(const QByteArray &data, qsizetype position = 0, bool references = false) : pos(position), d(data), refs(references) {}
    void skipSpace();
    std::optional<Obj> next(int depth = 0);
    std::optional<qint64> plainInt();
    qsizetype pos;

private:
    Obj readNumber();
    QByteArray readName();
    QByteArray readLiteral();
    QByteArray readHex();
    Obj readDict(int depth);
    QByteArray d;
    bool refs;
};

QByteArray formatNumber(double v, int decimals = 5);
void write(const Obj &o, QByteArray &out);

namespace filters {
QByteArray inflate(const QByteArray &in);
QByteArray deflate(const QByteArray &in);
QByteArray ascii85(const QByteArray &in);
QByteArray asciiHex(const QByteArray &in);
QByteArray runLength(const QByteArray &in);
QByteArray lzw(const QByteArray &in, int early);
QByteArray unpredict(const QByteArray &in, int predictor, int colors, int bits, int columns);
}
}

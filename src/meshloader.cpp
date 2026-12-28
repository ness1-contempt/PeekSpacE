// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

#include "meshloader.h"

#include <KLocalizedString>
#include <KArchiveDirectory>
#include <KZip>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMatrix4x4>
#include <QQuaternion>
#include <QUrl>
#include <QXmlStreamReader>
#include <QtEndian>

#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <vector>

namespace
{
constexpr qsizetype maxTriangles = 3'000'000;
constexpr qint64 maxFileSize = 512ll * 1024 * 1024;
constexpr int maxVisits = 100'000; // nodes and components: a hostile file can repeat them forever

struct Error {
    QString text;
};
[[noreturn]] void fail(const QString &text)
{
    throw Error{text};
}
[[noreturn]] void damaged()
{
    fail(i18n("Damaged or unreadable model"));
}

struct Shape {
    std::vector<QVector3D> points;
    std::vector<quint32> corners; // three per triangle
    bool zUp = false;
    double millimeters = 0;
    const std::atomic_bool &cancelled;

    explicit Shape(const std::atomic_bool &c)
        : cancelled(c)
    {
    }
    void check() const
    {
        if (cancelled.load(std::memory_order_relaxed)) {
            fail(QString());
        }
    }
    void triangle(quint32 a, quint32 b, quint32 c)
    {
        if (corners.size() / 3 >= size_t(maxTriangles)) {
            fail(i18n("Model too large to preview"));
        }
        corners.insert(corners.end(), {a, b, c});
        if (corners.size() % 98304 == 0) {
            check();
        }
    }
    void add(const std::vector<QVector3D> &p, const std::vector<quint32> &t, const QMatrix4x4 &matrix)
    {
        if (p.empty() || t.empty()) {
            return;
        }
        if (points.size() + p.size() > size_t(maxTriangles) * 3) {
            fail(i18n("Model too large to preview"));
        }
        const quint32 base = quint32(points.size());
        for (const QVector3D &v : p) {
            points.push_back(matrix.map(v));
        }
        for (size_t i = 0; i + 2 < t.size(); i += 3) {
            if (t[i] < p.size() && t[i + 1] < p.size() && t[i + 2] < p.size()) {
                triangle(base + t[i], base + t[i + 1], base + t[i + 2]);
            }
        }
    }
};

template<typename T>
T little(const char *data)
{
    return qFromLittleEndian<T>(data);
}

// Numbers written as text, always with a decimal point.
struct Text {
    const char *p;
    const char *end;

    void skipBlanks(bool lines)
    {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || (lines && *p == '\n'))) {
            ++p;
        }
    }
    QByteArrayView word(bool lines = true)
    {
        skipBlanks(lines);
        const char *start = p;
        while (p < end && !(*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
            ++p;
        }
        return QByteArrayView(start, p - start);
    }
    void nextLine()
    {
        while (p < end && *p != '\n') {
            ++p;
        }
        if (p < end) {
            ++p;
        }
    }
    template<typename T>
    bool number(T &value, bool lines = true)
    {
        QByteArrayView w = word(lines);
        if (w.startsWith('+')) {
            w = w.sliced(1);
        }
        return std::from_chars(w.data(), w.data() + w.size(), value).ec == std::errc();
    }
    bool point(QVector3D &v, bool lines = true)
    {
        float x, y, z;
        if (!number(x, lines) || !number(y, lines) || !number(z, lines)) {
            return false;
        }
        v = QVector3D(x, y, z);
        return true;
    }
};

// --- STL

void readStl(const QByteArray &data, Shape &shape)
{
    shape.zUp = true;
    shape.millimeters = 1;
    const quint32 count = data.size() >= 84 ? little<quint32>(data.constData() + 80) : 0;
    const bool fits = count > 0 && data.size() >= 84 + qint64(count) * 50;
    if (fits && (data.size() == 84 + qint64(count) * 50 || !data.startsWith("solid"))) {
        if (count > maxTriangles) {
            fail(i18n("Model too large to preview"));
        }
        shape.points.reserve(size_t(count) * 3);
        for (quint32 i = 0; i < count; ++i) {
            const char *p = data.constData() + 84 + qint64(i) * 50 + 12;
            for (int k = 0; k < 3; ++k, p += 12) {
                shape.points.emplace_back(little<float>(p), little<float>(p + 4), little<float>(p + 8));
            }
            shape.triangle(i * 3, i * 3 + 1, i * 3 + 2);
        }
        return;
    }
    Text text{data.constData(), data.constData() + data.size()};
    if (text.word() != "solid") {
        damaged();
    }
    while (text.p < text.end) {
        if (text.word() != "vertex") {
            continue;
        }
        QVector3D v;
        if (!text.point(v)) {
            damaged();
        }
        shape.points.push_back(v);
        if (shape.points.size() % 3 == 0) {
            const quint32 n = quint32(shape.points.size());
            shape.triangle(n - 3, n - 2, n - 1);
        }
    }
}

// --- OBJ

void readObj(const QByteArray &data, Shape &shape)
{
    Text text{data.constData(), data.constData() + data.size()};
    std::vector<quint32> face;
    for (; text.p < text.end; text.nextLine()) {
        const QByteArrayView key = text.word(false);
        if (key == "v") {
            QVector3D v;
            if (!text.point(v, false)) {
                damaged();
            }
            shape.points.push_back(v);
        } else if (key == "f") {
            face.clear();
            for (QByteArrayView w = text.word(false); !w.isEmpty() && w != "\\"; w = text.word(false)) {
                qint64 index = 0;
                std::from_chars(w.data(), w.data() + w.size(), index); // stops at the first slash
                index = index < 0 ? qint64(shape.points.size()) + index : index - 1;
                face.push_back(index >= 0 && index < std::numeric_limits<quint32>::max() ? quint32(index) : std::numeric_limits<quint32>::max());
            }
            for (size_t i = 2; i < face.size(); ++i) {
                shape.triangle(face[0], face[i - 1], face[i]);
            }
        }
    }
}

// --- PLY

void readPly(const QByteArray &data, Shape &shape)
{
    struct Property {
        QByteArray name, type, countType;
    };
    struct Element {
        QByteArray name;
        qint64 count = 0;
        std::vector<Property> properties;
    };
    shape.zUp = true;
    Text text{data.constData(), data.constData() + data.size()};
    if (text.word() != "ply") {
        damaged();
    }
    std::vector<Element> elements;
    QByteArray format;
    bool header = false;
    for (text.nextLine(); text.p < text.end; text.nextLine()) {
        const QByteArrayView key = text.word(false);
        if (key == "format") {
            format = text.word(false).toByteArray();
        } else if (key == "element") {
            Element e;
            e.name = text.word(false).toByteArray();
            if (!text.number(e.count, false) || e.count < 0) {
                damaged();
            }
            elements.push_back(e);
        } else if (key == "property" && !elements.empty()) {
            Property p;
            p.type = text.word(false).toByteArray();
            if (p.type == "list") {
                p.countType = text.word(false).toByteArray();
                p.type = text.word(false).toByteArray();
            }
            p.name = text.word(false).toByteArray();
            elements.back().properties.push_back(p);
        } else if (key == "end_header") {
            text.nextLine();
            header = true;
            break;
        }
    }
    if (!header) {
        damaged();
    }
    const bool ascii = format == "ascii";
    const bool big = format == "binary_big_endian";
    const auto value = [&](const QByteArray &type) -> double {
        if (ascii) {
            double v;
            if (!text.number(v)) {
                damaged();
            }
            return v;
        }
        const auto take = [&]<typename T>(T) -> double {
            if (text.end - text.p < qint64(sizeof(T))) {
                damaged();
            }
            const T v = big ? qFromBigEndian<T>(text.p) : qFromLittleEndian<T>(text.p);
            text.p += sizeof(T);
            return double(v);
        };
        if (type == "float" || type == "float32") return take(float());
        if (type == "double" || type == "float64") return take(double());
        if (type == "uchar" || type == "uint8") return take(quint8());
        if (type == "char" || type == "int8") return take(qint8());
        if (type == "ushort" || type == "uint16") return take(quint16());
        if (type == "short" || type == "int16") return take(qint16());
        if (type == "uint" || type == "uint32") return take(quint32());
        if (type == "int" || type == "int32") return take(qint32());
        damaged();
    };
    std::vector<quint32> face;
    for (const Element &e : elements) {
        if (e.properties.empty()) {
            continue;
        }
        for (qint64 i = 0; i < e.count; ++i) {
            if (i % 65536 == 0) {
                shape.check();
            }
            QVector3D v;
            for (const Property &p : e.properties) {
                if (p.countType.isEmpty()) {
                    const float number = float(value(p.type));
                    if (p.name == "x") v.setX(number);
                    if (p.name == "y") v.setY(number);
                    if (p.name == "z") v.setZ(number);
                    continue;
                }
                const double count = value(p.countType);
                if (!(count >= 0 && count < 100000)) {
                    damaged();
                }
                face.clear();
                for (int k = 0; k < int(count); ++k) {
                    const double index = value(p.type);
                    face.push_back(index >= 0 && index < 4e9 ? quint32(index) : std::numeric_limits<quint32>::max());
                }
                if (e.name == "face" && (p.name == "vertex_indices" || p.name == "vertex_index")) {
                    for (size_t k = 2; k < face.size(); ++k) {
                        shape.triangle(face[0], face[k - 1], face[k]);
                    }
                }
            }
            if (e.name == "vertex") {
                shape.points.push_back(v);
            }
        }
    }
}

// --- 3MF

class ThreeMf
{
public:
    ThreeMf(const QString &path, Shape &shape)
        : m_zip(path)
        , m_shape(shape)
    {
    }

    void read()
    {
        if (!m_zip.open(QIODevice::ReadOnly)) {
            damaged();
        }
        m_shape.zUp = true;
        QString root = QStringLiteral("3D/3dmodel.model");
        if (const KArchiveFile *file = m_zip.directory()->file(QStringLiteral("_rels/.rels"))) {
            std::unique_ptr<QIODevice> device(file->createDevice());
            QXmlStreamReader xml(device.get());
            while (!xml.atEnd() && !xml.hasError()) { // with truncated data atEnd() stays false
                if (xml.readNext() == QXmlStreamReader::StartElement && xml.attributes().value(QLatin1String("Type")).endsWith(QLatin1String("/3dmodel"))) {
                    root = xml.attributes().value(QLatin1String("Target")).toString();
                }
            }
        }
        root = clean(root);
        parse(root, true);
        for (const Component &item : m_items) {
            place(item, QMatrix4x4(), 0);
        }
    }

private:
    struct Component {
        QString path;
        QString id;
        QMatrix4x4 matrix;
    };
    struct Object {
        std::vector<QVector3D> points;
        std::vector<quint32> corners;
        std::vector<Component> components;
        bool hidden = false;
    };

    static QString clean(QString path)
    {
        while (path.startsWith(QLatin1Char('/'))) {
            path.remove(0, 1);
        }
        return path;
    }

    static QMatrix4x4 matrix(QStringView text)
    {
        const auto parts = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (parts.size() != 12) {
            return {};
        }
        float m[12];
        for (int i = 0; i < 12; ++i) {
            m[i] = parts.at(i).toFloat();
        }
        return QMatrix4x4(m[0], m[3], m[6], m[9], m[1], m[4], m[7], m[10], m[2], m[5], m[8], m[11], 0, 0, 0, 1);
    }

    void parse(const QString &path, bool root)
    {
        if (m_parsed.contains(path)) {
            return;
        }
        m_parsed.insert(path, true);
        const KArchiveFile *file = m_zip.directory()->file(path);
        if (!file) {
            damaged();
        }
        std::unique_ptr<QIODevice> device(file->createDevice());
        QXmlStreamReader xml(device.get());
        Object *object = nullptr;
        qint64 steps = 0;
        while (!xml.atEnd() && !xml.hasError()) { // with truncated data atEnd() stays false
            const auto token = xml.readNext();
            if (++steps % 65536 == 0) {
                m_shape.check();
            }
            if (token == QXmlStreamReader::EndElement && xml.name() == QLatin1String("object")) {
                object = nullptr;
            }
            if (token != QXmlStreamReader::StartElement) {
                continue;
            }
            const QStringView name = xml.name();
            const QXmlStreamAttributes a = xml.attributes();
            if (name == QLatin1String("vertex") && object) {
                if (object->points.size() > size_t(maxTriangles) * 3) {
                    fail(i18n("Model too large to preview"));
                }
                object->points.emplace_back(a.value(QLatin1String("x")).toFloat(), a.value(QLatin1String("y")).toFloat(), a.value(QLatin1String("z")).toFloat());
            } else if (name == QLatin1String("triangle") && object) {
                if (object->corners.size() > size_t(maxTriangles) * 3) {
                    fail(i18n("Model too large to preview"));
                }
                for (const QLatin1String key : {QLatin1String("v1"), QLatin1String("v2"), QLatin1String("v3")}) {
                    object->corners.push_back(a.value(key).toUInt());
                }
            } else if (name == QLatin1String("object")) {
                object = &m_objects[{path, a.value(QLatin1String("id")).toString()}];
                // "other" marks slicer modifiers: volumes that are not printed.
                const auto type = a.value(QLatin1String("type"));
                object->hidden = type == QLatin1String("other") || type == QLatin1String("support") || type == QLatin1String("solidsupport");
            } else if ((name == QLatin1String("component") && object) || (name == QLatin1String("item") && root)) {
                Component c{path, a.value(QLatin1String("objectid")).toString(), matrix(a.value(QLatin1String("transform")))};
                for (const QXmlStreamAttribute &attribute : a) {
                    if (attribute.name() == QLatin1String("path")) { // p:path, estensione "production"
                        c.path = clean(attribute.value().toString());
                    }
                }
                if (object) {
                    object->components.push_back(c);
                } else {
                    m_items.push_back(c);
                }
            } else if (name == QLatin1String("model") && root) {
                const auto unit = a.value(QLatin1String("unit"));
                m_shape.millimeters = unit == QLatin1String("micron") ? 0.001
                    : unit == QLatin1String("centimeter")             ? 10
                    : unit == QLatin1String("meter")                  ? 1000
                    : unit == QLatin1String("inch")                   ? 25.4
                    : unit == QLatin1String("foot")                   ? 304.8
                                                                      : 1;
            }
        }
        if (xml.hasError()) {
            damaged();
        }
    }

    void place(const Component &component, const QMatrix4x4 &parent, int depth)
    {
        if (depth > 16 || ++m_visits > maxVisits) {
            return;
        }
        m_shape.check();
        parse(component.path, false);
        const auto it = m_objects.find({component.path, component.id});
        if (it == m_objects.end() || it->second.hidden) {
            return;
        }
        const QMatrix4x4 matrix = parent * component.matrix;
        m_shape.add(it->second.points, it->second.corners, matrix);
        for (const Component &child : it->second.components) {
            place(child, matrix, depth + 1);
        }
    }

    KZip m_zip;
    Shape &m_shape;
    QHash<QString, bool> m_parsed;
    std::map<std::pair<QString, QString>, Object> m_objects;
    std::vector<Component> m_items;
    int m_visits = 0;
};

// --- glTF and GLB

class Gltf
{
public:
    Gltf(const QByteArray &data, const QString &path, Shape &shape)
        : m_shape(shape)
        , m_folder(QFileInfo(path).absolutePath())
    {
        QByteArray json = data;
        if (data.startsWith("glTF")) {
            json.clear();
            for (qint64 at = 12; at + 8 <= data.size();) {
                const qint64 size = little<quint32>(data.constData() + at);
                const quint32 type = little<quint32>(data.constData() + at + 4);
                if (at + 8 + size > data.size()) {
                    damaged();
                }
                if (type == 0x4E4F534A && json.isEmpty()) {
                    json = data.mid(at + 8, size);
                } else if (type == 0x004E4942 && m_binary.isEmpty()) {
                    m_binary = data.mid(at + 8, size);
                }
                at += 8 + size;
            }
        }
        m_json = QJsonDocument::fromJson(json).object();
        if (m_json.isEmpty()) {
            damaged();
        }
    }

    void read()
    {
        m_nodes = m_json.value(QLatin1String("nodes")).toArray();
        m_world.resize(size_t(m_nodes.size()));
        m_seen.assign(size_t(m_nodes.size()), false);
        const QJsonArray scenes = m_json.value(QLatin1String("scenes")).toArray();
        const QJsonArray roots = scenes.at(m_json.value(QLatin1String("scene")).toInt()).toObject().value(QLatin1String("nodes")).toArray();
        for (const QJsonValue &node : roots) {
            visit(node.toInt(-1), QMatrix4x4(), 0);
        }
        for (qsizetype i = 0; i < m_nodes.size(); ++i) {
            const QJsonObject node = m_nodes.at(i).toObject();
            if (!m_seen[size_t(i)] || !node.contains(QLatin1String("mesh"))) {
                continue;
            }
            QMatrix4x4 matrix = m_world[size_t(i)];
            if (node.contains(QLatin1String("skin"))) {
                matrix = skinMatrix(node.value(QLatin1String("skin")).toInt());
            }
            const QJsonObject mesh = m_json.value(QLatin1String("meshes")).toArray().at(node.value(QLatin1String("mesh")).toInt(-1)).toObject();
            for (const QJsonValue &p : mesh.value(QLatin1String("primitives")).toArray()) {
                primitive(p.toObject(), matrix);
            }
        }
    }

private:
    void visit(int index, const QMatrix4x4 &parent, int depth)
    {
        if (index < 0 || index >= m_nodes.size() || depth > 256 || m_seen[size_t(index)]) {
            return;
        }
        m_seen[size_t(index)] = true;
        const QJsonObject node = m_nodes.at(index).toObject();
        QMatrix4x4 local;
        const QJsonArray m = node.value(QLatin1String("matrix")).toArray();
        if (m.size() == 16) {
            float values[16];
            for (int i = 0; i < 16; ++i) {
                values[i] = float(m.at(i).toDouble());
            }
            local = QMatrix4x4(values).transposed(); // glTF is column-major
        } else {
            const auto number = [&](const char *key, int i, double fallback) {
                return float(node.value(QLatin1String(key)).toArray().at(i).toDouble(fallback));
            };
            local.translate(number("translation", 0, 0), number("translation", 1, 0), number("translation", 2, 0));
            local.rotate(QQuaternion(number("rotation", 3, 1), number("rotation", 0, 0), number("rotation", 1, 0), number("rotation", 2, 0)));
            local.scale(number("scale", 0, 1), number("scale", 1, 1), number("scale", 2, 1));
        }
        m_world[size_t(index)] = parent * local;
        for (const QJsonValue &child : node.value(QLatin1String("children")).toArray()) {
            visit(child.toInt(-1), m_world[size_t(index)], depth + 1);
        }
    }

    // Rigged characters: in the rest pose every bone gives the same matrix, the first is enough.
    QMatrix4x4 skinMatrix(int index)
    {
        const QJsonObject skin = m_json.value(QLatin1String("skins")).toArray().at(index).toObject();
        const int joint = skin.value(QLatin1String("joints")).toArray().at(0).toInt(-1);
        QMatrix4x4 result;
        if (joint >= 0 && joint < m_nodes.size() && m_seen[size_t(joint)]) {
            result = m_world[size_t(joint)];
            if (skin.contains(QLatin1String("inverseBindMatrices"))) {
                const auto values = numbers(skin.value(QLatin1String("inverseBindMatrices")).toInt(-1), 16, 1);
                result *= QMatrix4x4(values.data()).transposed();
            }
        }
        return result;
    }

    const QByteArray &buffer(int index)
    {
        const auto it = m_buffers.constFind(index);
        if (it != m_buffers.constEnd()) {
            return *it;
        }
        const QString uri = m_json.value(QLatin1String("buffers")).toArray().at(index).toObject().value(QLatin1String("uri")).toString();
        QByteArray data;
        if (uri.isEmpty()) {
            data = m_binary;
        } else if (uri.startsWith(QLatin1String("data:"))) {
            data = QByteArray::fromBase64(QStringView(uri).mid(uri.indexOf(QLatin1Char(',')) + 1).toLatin1());
        } else {
            const QString name = QUrl::fromPercentEncoding(uri.toUtf8());
            const QFileInfo info(QDir(m_folder), name);
            if (QDir::isAbsolutePath(name) || name.contains(QLatin1String("://")) || !info.isFile() || info.size() > maxFileSize) {
                fail(i18n("The linked file %1 is missing", QFileInfo(name).fileName()));
            }
            QFile file(info.filePath());
            if (file.open(QIODevice::ReadOnly)) {
                data = file.readAll();
            }
        }
        return *m_buffers.insert(index, data);
    }

    // Reads the values of an accessor; limit = maximum number of elements, -1 = all.
    std::vector<float> numbers(int index, int components, qint64 limit = -1)
    {
        std::vector<float> result;
        read(index, components, limit, [&](double v) {
            result.push_back(float(v));
        });
        return result;
    }

    template<typename Sink>
    void read(int index, int components, qint64 limit, Sink sink)
    {
        const QJsonObject accessor = m_json.value(QLatin1String("accessors")).toArray().at(index).toObject();
        const QJsonObject view = m_json.value(QLatin1String("bufferViews")).toArray().at(accessor.value(QLatin1String("bufferView")).toInt(-1)).toObject();
        if (view.isEmpty()) {
            damaged();
        }
        if (view.value(QLatin1String("extensions")).toObject().contains(QLatin1String("EXT_meshopt_compression"))) {
            compressed();
        }
        const int type = accessor.value(QLatin1String("componentType")).toInt();
        const int size = type == 5120 || type == 5121 ? 1 : type == 5122 || type == 5123 ? 2 : type == 5125 || type == 5126 ? 4 : 0;
        const bool normalized = accessor.value(QLatin1String("normalized")).toBool();
        qint64 count = accessor.value(QLatin1String("count")).toInteger();
        const qint64 stride = view.value(QLatin1String("byteStride")).toInteger(qint64(size) * components);
        const qint64 offset = view.value(QLatin1String("byteOffset")).toInteger() + accessor.value(QLatin1String("byteOffset")).toInteger();
        const QByteArray &data = buffer(view.value(QLatin1String("buffer")).toInt());
        if (size == 0 || count <= 0 || count > maxTriangles * 3 || stride < size || stride > 4096 || offset < 0 || offset > data.size()
            || offset + (count - 1) * stride + qint64(size) * components > data.size()) {
            damaged();
        }
        if (limit >= 0) {
            count = qMin(count, limit);
        }
        for (qint64 i = 0; i < count; ++i) {
            const char *p = data.constData() + offset + i * stride;
            for (int k = 0; k < components; ++k, p += size) {
                double v = 0;
                double scale = 1;
                switch (type) {
                case 5120: v = qint8(*p); scale = 127; break;
                case 5121: v = quint8(*p); scale = 255; break;
                case 5122: v = little<qint16>(p); scale = 32767; break;
                case 5123: v = little<quint16>(p); scale = 65535; break;
                case 5125: v = little<quint32>(p); break;
                case 5126: v = little<float>(p); break;
                }
                sink(normalized ? qMax(v / scale, -1.0) : v);
            }
        }
    }

    [[noreturn]] void compressed()
    {
        fail(i18n("Compressed model: this kind of compression is not supported"));
    }

    void primitive(const QJsonObject &p, const QMatrix4x4 &matrix)
    {
        const int mode = p.value(QLatin1String("mode")).toInt(4);
        if (mode < 4 || mode > 6) {
            return; // points and lines
        }
        if (p.value(QLatin1String("extensions")).toObject().contains(QLatin1String("KHR_draco_mesh_compression"))) {
            compressed();
        }
        const std::vector<float> values = numbers(p.value(QLatin1String("attributes")).toObject().value(QLatin1String("POSITION")).toInt(-1), 3);
        std::vector<QVector3D> points;
        points.reserve(values.size() / 3);
        for (size_t i = 0; i + 2 < values.size(); i += 3) {
            points.emplace_back(values[i], values[i + 1], values[i + 2]);
        }
        std::vector<quint32> order;
        if (p.contains(QLatin1String("indices"))) {
            read(p.value(QLatin1String("indices")).toInt(-1), 1, -1, [&](double v) {
                order.push_back(quint32(v));
            });
        } else {
            for (quint32 i = 0; i < points.size(); ++i) {
                order.push_back(i);
            }
        }
        if (mode != 4) { // strip or fan
            std::vector<quint32> list;
            for (size_t i = 2; i < order.size(); ++i) {
                const quint32 first = mode == 6 ? order[0] : order[i - 2];
                const bool flip = mode == 5 && i % 2;
                list.insert(list.end(), {first, flip ? order[i] : order[i - 1], flip ? order[i - 1] : order[i]});
            }
            order.swap(list);
        }
        m_shape.add(points, order, matrix);
    }

    Shape &m_shape;
    QString m_folder;
    QByteArray m_binary;
    QJsonObject m_json;
    QJsonArray m_nodes;
    std::vector<QMatrix4x4> m_world;
    std::vector<bool> m_seen;
    QHash<int, QByteArray> m_buffers;
};

// --- Binary FBX

class Fbx
{
public:
    Fbx(const QByteArray &data, Shape &shape)
        : m_data(data)
        , m_shape(shape)
    {
    }

    void read()
    {
        if (!m_data.startsWith("Kaydara FBX Binary") || m_data.size() < 40) {
            if (m_data.left(4096).contains("FBX")) {
                fail(i18n("Text FBX is not supported"));
            }
            damaged();
        }
        m_wide = little<quint32>(m_data.constData() + 23) >= 7500;
        for (qint64 at = 27; at < m_data.size();) {
            Node node;
            if (!parse(at, m_data.size(), node, 0)) {
                break;
            }
            if (node.name == "GlobalSettings") {
                const Values settings = properties(node);
                m_shape.zUp = settings.value("UpAxis", {1}).value(0) == 2;
            } else if (node.name == "Objects") {
                objects(node);
            } else if (node.name == "Connections") {
                for (const Node &c : node.children) {
                    if (c.values.size() >= 3 && text(c.values[0]) == "OO") {
                        m_parents[number(c.values[1])].push_back(number(c.values[2]));
                    }
                }
            }
        }
        for (const auto &[id, geometry] : m_geometries) {
            for (const qint64 model : m_parents[id]) {
                if (m_models.count(model)) {
                    m_shape.add(geometry.points, geometry.corners, world(model, 0) * m_models[model].geometric);
                }
            }
        }
    }

private:
    struct Value {
        char type;
        qint64 at; // position of the content
    };
    struct Node {
        QByteArray name;
        std::vector<Value> values;
        std::vector<Node> children;
        const Node *child(const char *key) const
        {
            for (const Node &n : children) {
                if (n.name == key) {
                    return &n;
                }
            }
            return nullptr;
        }
    };
    struct Geometry {
        std::vector<QVector3D> points;
        std::vector<quint32> corners;
    };
    struct Model {
        QMatrix4x4 local;
        QMatrix4x4 geometric;
    };
    using Values = QHash<QByteArray, QList<double>>;

    const char *need(qint64 at, qint64 size) const
    {
        if (at < 0 || size < 0 || at > m_data.size() || size > m_data.size() - at) {
            damaged();
        }
        return m_data.constData() + at;
    }

    bool parse(qint64 &at, qint64 limit, Node &node, int depth)
    {
        const int width = m_wide ? 8 : 4;
        if (depth > 32 || at + width * 3 + 1 > limit) {
            return false;
        }
        const auto word = [&](int i) {
            const char *p = need(at + i * width, width);
            return m_wide ? qint64(little<quint64>(p)) : qint64(little<quint32>(p));
        };
        const qint64 end = word(0);
        const qint64 count = word(1);
        const qint64 listSize = word(2);
        if (end == 0) {
            return false; // end of the list
        }
        const int nameSize = quint8(*need(at + width * 3, 1));
        qint64 p = at + width * 3 + 1;
        node.name = QByteArray(need(p, nameSize), nameSize);
        p += nameSize;
        if (end <= at || end > limit || listSize < 0 || listSize > end - p) {
            damaged();
        }
        const qint64 listEnd = p + listSize;
        for (qint64 i = 0; i < count; ++i) {
            const char type = *need(p++, 1);
            node.values.push_back({type, p});
            switch (type) {
            case 'C': case 'B': p += 1; break;
            case 'Y': p += 2; break;
            case 'I': case 'F': p += 4; break;
            case 'D': case 'L': p += 8; break;
            case 'S': case 'R': p += 4 + qint64(little<quint32>(need(p, 4))); break;
            case 'f': case 'd': case 'l': case 'i': case 'b': case 'c': {
                // Array: number of elements, whether it is compressed, compressed size in bytes.
                const qint64 length = little<quint32>(need(p, 4));
                const bool packed = little<quint32>(need(p + 4, 4)) != 0;
                const qint64 stored = little<quint32>(need(p + 8, 4));
                p += 12 + (packed ? stored : length * elementSize(type));
                break;
            }
            default: damaged();
            }
            if (p > listEnd) {
                damaged();
            }
        }
        p = listEnd;
        // Embedded textures and animations are not needed.
        if (node.name != "Video" && node.name != "AnimationCurve") {
            while (p < end) {
                Node child;
                if (!parse(p, end, child, depth + 1)) {
                    break;
                }
                node.children.push_back(std::move(child));
            }
        }
        m_shape.check();
        at = end;
        return true;
    }

    static int elementSize(char type) { return type == 'd' || type == 'l' ? 8 : type == 'f' || type == 'i' ? 4 : 1; }

    double real(const Value &v) const
    {
        switch (v.type) {
        case 'C': case 'B': return quint8(*need(v.at, 1));
        case 'Y': return little<qint16>(need(v.at, 2));
        case 'I': return little<qint32>(need(v.at, 4));
        case 'F': return little<float>(need(v.at, 4));
        case 'D': return little<double>(need(v.at, 8));
        case 'L': return double(little<qint64>(need(v.at, 8)));
        }
        return 0;
    }
    qint64 number(const Value &v) const { return v.type == 'L' ? little<qint64>(need(v.at, 8)) : qint64(real(v)); }
    QByteArray text(const Value &v) const
    {
        if (v.type != 'S') {
            return {};
        }
        const qint64 size = little<quint32>(need(v.at, 4));
        return QByteArray(need(v.at + 4, size), size);
    }

    template<typename Sink>
    void array(const Node *node, Sink sink) const
    {
        if (!node || node->values.empty()) {
            return;
        }
        const Value &v = node->values[0];
        const int size = elementSize(v.type);
        if (size == 1) {
            return; // numbers only
        }
        const qint64 count = little<quint32>(need(v.at, 4));
        const bool packed = little<quint32>(need(v.at + 4, 4)) == 1;
        if (count > maxTriangles * 9) {
            fail(i18n("Model too large to preview"));
        }
        QByteArray content;
        if (packed) {
            const qint64 stored = little<quint32>(need(v.at + 8, 4));
            QByteArray input(4, 0);
            qToBigEndian<quint32>(quint32(count * size), input.data()); // qUncompress wants the size in front
            input.append(need(v.at + 12, stored), stored);
            content = qUncompress(input);
        } else {
            content = QByteArray::fromRawData(need(v.at + 12, count * size), count * size);
        }
        if (content.size() < count * size) {
            damaged();
        }
        for (qint64 i = 0; i < count; ++i) {
            const char *p = content.constData() + i * size;
            sink(v.type == 'd' ? little<double>(p) : v.type == 'f' ? double(little<float>(p)) : v.type == 'i' ? double(little<qint32>(p)) : double(little<qint64>(p)));
        }
    }

    Values properties(const Node &node) const
    {
        Values result;
        if (const Node *list = node.child("Properties70")) {
            for (const Node &p : list->children) {
                if (p.values.size() < 5) {
                    continue;
                }
                QList<double> numbers;
                for (size_t i = 4; i < p.values.size(); ++i) {
                    numbers << real(p.values[i]);
                }
                result.insert(text(p.values[0]), numbers);
            }
        }
        return result;
    }

    static QMatrix4x4 rotation(const QVector3D &degrees, int order)
    {
        static constexpr const char *orders[] = {"XYZ", "XZY", "YZX", "YXZ", "ZXY", "ZYX"};
        QMatrix4x4 result;
        const char *axes = orders[order >= 0 && order < 6 ? order : 0];
        for (int i = 2; i >= 0; --i) {
            const int axis = axes[i] - 'X';
            result.rotate(degrees[axis], axis == 0, axis == 1, axis == 2);
        }
        return result;
    }

    void objects(const Node &list)
    {
        for (const Node &node : list.children) {
            if (node.values.empty()) {
                continue;
            }
            const qint64 id = number(node.values[0]);
            if (node.name == "Geometry" && node.child("PolygonVertexIndex")) {
                Geometry &g = m_geometries[id];
                float p[3];
                int k = 0;
                array(node.child("Vertices"), [&](double v) {
                    p[k++] = float(v);
                    if (k == 3) {
                        g.points.emplace_back(p[0], p[1], p[2]);
                        k = 0;
                    }
                });
                std::vector<quint32> face;
                array(node.child("PolygonVertexIndex"), [&](double v) {
                    const bool last = v < 0; // the last vertex of a polygon is stored negated
                    face.push_back(quint32(last ? -v - 1 : v));
                    if (last) {
                        for (size_t i = 2; i < face.size(); ++i) {
                            g.corners.insert(g.corners.end(), {face[0], face[i - 1], face[i]});
                        }
                        face.clear();
                    }
                });
            } else if (node.name == "Model") {
                const Values values = properties(node);
                const auto vector = [&](const char *key, float fallback = 0) {
                    const QList<double> v = values.value(key);
                    return v.size() >= 3 ? QVector3D(float(v[0]), float(v[1]), float(v[2])) : QVector3D(fallback, fallback, fallback);
                };
                const int order = int(values.value("RotationOrder").value(0));
                const QVector3D rotationPivot = vector("RotationPivot");
                const QVector3D scalingPivot = vector("ScalingPivot");
                Model &m = m_models[id];
                m.local.translate(vector("Lcl Translation") + vector("RotationOffset") + rotationPivot);
                m.local *= rotation(vector("PreRotation"), 0) * rotation(vector("Lcl Rotation"), order) * rotation(vector("PostRotation"), 0).inverted();
                m.local.translate(-rotationPivot + vector("ScalingOffset") + scalingPivot);
                m.local.scale(vector("Lcl Scaling", 1));
                m.local.translate(-scalingPivot);
                m.geometric.translate(vector("GeometricTranslation"));
                m.geometric *= rotation(vector("GeometricRotation"), 0);
                m.geometric.scale(vector("GeometricScaling", 1));
            }
        }
    }

    QMatrix4x4 world(qint64 id, int depth)
    {
        const auto it = m_models.find(id);
        if (it == m_models.end() || depth > 256) {
            return {};
        }
        for (const qint64 parent : m_parents[id]) {
            if (m_models.count(parent)) {
                return world(parent, depth + 1) * it->second.local;
            }
        }
        return it->second.local;
    }

    QByteArray m_data;
    Shape &m_shape;
    bool m_wide = false;
    std::map<qint64, Geometry> m_geometries;
    std::map<qint64, Model> m_models;
    std::map<qint64, std::vector<qint64>> m_parents;
};

// --- Triangles ready for the graphics card

// Merges vertices at the same point: many formats repeat them for every face.
void weld(Shape &shape)
{
    size_t size = 16;
    while (size < shape.points.size() * 2) {
        size *= 2;
    }
    constexpr quint32 none = std::numeric_limits<quint32>::max();
    std::vector<quint32> table(size, none);
    std::vector<quint32> remap(shape.points.size());
    std::vector<QVector3D> unique;
    for (size_t i = 0; i < shape.points.size(); ++i) {
        const QVector3D v = shape.points[i] + QVector3D(0, 0, 0); // -0 becomes 0
        quint32 bits[3];
        const float values[3] = {v.x(), v.y(), v.z()};
        std::memcpy(bits, values, sizeof bits);
        quint64 hash = (bits[0] * 0x9E3779B97F4A7C15ull) ^ (bits[1] * 0xC2B2AE3D27D4EB4Full) ^ (bits[2] * 0x165667B19E3779F9ull);
        hash ^= hash >> 29;
        size_t slot = hash & (size - 1);
        while (table[slot] != none) {
            const QVector3D &o = unique[table[slot]];
            if (o.x() == v.x() && o.y() == v.y() && o.z() == v.z()) {
                break;
            }
            slot = (slot + 1) & (size - 1);
        }
        if (table[slot] == none) {
            table[slot] = quint32(unique.size());
            unique.push_back(v);
        }
        remap[i] = table[slot];
    }
    for (quint32 &c : shape.corners) {
        c = remap[c];
    }
    shape.points.swap(unique);
}

Mesh finish(Shape &shape)
{
    // Drop triangles with wrong indices or invalid coordinates.
    const auto good = [&](quint32 i) {
        // The comparison is also false for non-numeric values.
        return i < shape.points.size() && std::abs(shape.points[i].x()) < 1e12f && std::abs(shape.points[i].y()) < 1e12f && std::abs(shape.points[i].z()) < 1e12f;
    };
    size_t kept = 0;
    for (size_t i = 0; i + 2 < shape.corners.size(); i += 3) {
        if (good(shape.corners[i]) && good(shape.corners[i + 1]) && good(shape.corners[i + 2])) {
            for (int k = 0; k < 3; ++k) {
                shape.corners[kept++] = shape.corners[i + k];
            }
        }
    }
    shape.corners.resize(kept);
    if (kept == 0) {
        fail(i18n("The file contains no surfaces to show"));
    }
    if (shape.zUp) {
        for (QVector3D &v : shape.points) {
            v = QVector3D(v.x(), v.z(), -v.y());
        }
    }
    for (QVector3D &v : shape.points) { // an invalid value would never find its place in the table
        if (!std::isfinite(v.x()) || !std::isfinite(v.y()) || !std::isfinite(v.z())) {
            v = QVector3D();
        }
    }
    shape.check();
    weld(shape);
    shape.check();

    const size_t faces = kept / 3;
    std::vector<QVector3D> weighted(faces); // length proportional to the area
    std::vector<QVector3D> normals(faces);
    std::vector<quint32> first(shape.points.size() + 1, 0);
    for (size_t f = 0; f < faces; ++f) {
        const quint32 *c = &shape.corners[f * 3];
        const QVector3D &a = shape.points[c[0]];
        const QVector3D u = shape.points[c[1]] - a;
        const QVector3D w = shape.points[c[2]] - a;
        // In double precision: with tiny triangles the float product vanishes.
        const double x = double(u.y()) * w.z() - double(u.z()) * w.y();
        const double y = double(u.z()) * w.x() - double(u.x()) * w.z();
        const double z = double(u.x()) * w.y() - double(u.y()) * w.x();
        const double length = std::sqrt(x * x + y * y + z * z);
        weighted[f] = QVector3D(float(x), float(y), float(z));
        normals[f] = length > 0 ? QVector3D(float(x / length), float(y / length), float(z / length)) : QVector3D(0, 1, 0);
        for (int k = 0; k < 3; ++k) {
            ++first[c[k] + 1];
        }
    }
    for (size_t i = 1; i < first.size(); ++i) {
        first[i] += first[i - 1];
    }
    std::vector<quint32> around(kept);
    std::vector<quint32> next(first.begin(), first.end() - 1);
    for (size_t i = 0; i < kept; ++i) {
        around[next[shape.corners[i]]++] = quint32(i / 3);
    }
    shape.check();

    Mesh mesh;
    mesh.triangles = qsizetype(faces);
    mesh.millimeters = shape.millimeters;
    mesh.vertices.resize(qsizetype(kept) * 6 * qsizetype(sizeof(float)));
    float *out = reinterpret_cast<float *>(mesh.vertices.data());
    mesh.min = mesh.max = shape.points[shape.corners[0]];
    for (size_t i = 0; i < kept; ++i) {
        if (i % 98304 == 0) {
            shape.check();
        }
        const quint32 vertex = shape.corners[i];
        const QVector3D &p = shape.points[vertex];
        const QVector3D own = normals[i / 3];
        QVector3D normal;
        // Smooth curves and sharp edges: only faces less than 40° apart are blended.
        if (first[vertex + 1] - first[vertex] <= 256) {
            for (quint32 k = first[vertex]; k < first[vertex + 1]; ++k) {
                if (QVector3D::dotProduct(own, normals[around[k]]) > 0.766f) {
                    normal += weighted[around[k]];
                }
            }
        }
        const float length = std::sqrt(QVector3D::dotProduct(normal, normal));
        normal = length > 0 && std::isfinite(length) ? normal / length : own;
        for (int k = 0; k < 3; ++k) {
            *out++ = p[k];
            mesh.min[k] = qMin(mesh.min[k], p[k]);
            mesh.max[k] = qMax(mesh.max[k], p[k]);
        }
        for (int k = 0; k < 3; ++k) {
            *out++ = normal[k];
        }
    }
    return mesh;
}
}

bool MeshLoader::handles(const QString &path)
{
    static const QStringList suffixes{QStringLiteral("stl"), QStringLiteral("3mf"), QStringLiteral("obj"), QStringLiteral("ply"),
                                      QStringLiteral("glb"), QStringLiteral("gltf"), QStringLiteral("fbx")};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

Mesh MeshLoader::load(const QString &path, const std::atomic_bool &cancelled)
{
    Mesh result;
    try {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            damaged();
        }
        if (file.size() > maxFileSize) {
            fail(i18n("Model too large to preview"));
        }
        Shape shape(cancelled);
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (suffix == QLatin1String("3mf")) {
            ThreeMf(path, shape).read();
        } else {
            const QByteArray data = file.readAll();
            if (suffix == QLatin1String("stl")) {
                readStl(data, shape);
            } else if (suffix == QLatin1String("obj")) {
                readObj(data, shape);
            } else if (suffix == QLatin1String("ply")) {
                readPly(data, shape);
            } else if (suffix == QLatin1String("fbx")) {
                Fbx(data, shape).read();
            } else {
                Gltf(data, path, shape).read();
            }
        }
        result = finish(shape);
    } catch (const Error &error) {
        result.error = error.text;
    } catch (const std::bad_alloc &) {
        result.error = i18n("Model too large to preview");
    }
    return result;
}

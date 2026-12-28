#include "core/UiText.h"
#include "OcrStructure.h"
#include "OcrRuntime.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonDocument>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QThread>
#include <algorithm>
#include <array>
#include <cmath>

namespace mread {
QString OcrRegion::label() const
{
    static constexpr const char *names[] = {
        "abstract", "algorithm", "aside_text", "chart", "content", "display_formula",
        "doc_title", "figure_title", "footer", "footer_image", "footnote", "formula_number",
        "header", "header_image", "image", "inline_formula", "number", "paragraph_title",
        "reference", "reference_content", "seal", "table", "text", "vertical_text", "vision_footnote"
    };
    return type >= 0 && type < int(std::size(names)) ? QString::fromLatin1(names[type]) : QStringLiteral("text");
}

#ifdef MOREAD_HAS_OCR
namespace {
QString path(const QString &name) { return ocr::asset(QStringLiteral("structure/") + name); }

void check(bool ok)
{
    if (!ok) throw BookLoadError(uiTr("文档分析模型或输出不匹配，请检查安装目录"));
}

using V = Ort::Value;
using Tensors = std::vector<V>;
using Dims = std::vector<int64_t>;

template<typename T>
V tensor(T *values, size_t count, const Dims &shape)
{
    // Standalone region extraction may run before the text detector.
    (void)ocr::environment();
    auto cpu = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    return V::CreateTensor<T>(cpu, values, count, shape.data(), shape.size());
}

struct Network {
    Ort::Session session{nullptr};
    Tensors run(const QString &model, Tensors &inputs, size_t outputCount = 1)
    {
        if (!session) {
            auto &environment = ocr::environment();
            auto options = ocr::options(qBound(1, QThread::idealThreadCount() / 3, 3));
            session = Ort::Session(environment, path(model + QStringLiteral(".onnx")).toStdWString().c_str(), options);
        }
        check(session.GetInputCount() == inputs.size() && outputCount <= session.GetOutputCount());
        Ort::AllocatorWithDefaultOptions alloc;
        std::vector<Ort::AllocatedStringPtr> names;
        std::vector<const char *> in, out;
        for (size_t i = 0; i < inputs.size(); ++i)
            in.push_back(names.emplace_back(session.GetInputNameAllocated(i, alloc)).get());
        for (size_t i = 0; i < outputCount; ++i)
            out.push_back(names.emplace_back(session.GetOutputNameAllocated(i, alloc)).get());
        return session.Run(Ort::RunOptions{nullptr}, in.data(), inputs.data(), in.size(), out.data(), out.size());
    }
};

Dims shape(const V &value)
{
    check(value.IsTensor());
    const auto info = value.GetTensorTypeAndShapeInfo();
    check(info.GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT);
    return info.GetShape();
}

// NCHW. Table inputs use post-normalization bottom/right padding.
std::vector<float> planes(const QImage &source, const QSize &padded, bool normalize, bool bgr)
{
    const auto image = source.convertToFormat(QImage::Format_RGB888);
    check(!image.isNull() && padded.width() >= image.width() && padded.height() >= image.height());
    const auto area = padded.width() * padded.height();
    std::vector<float> data(3 * area);
    constexpr float mean[] = {.485f, .456f, .406f}, deviation[] = {.229f, .224f, .225f};
    for (int y = 0; y < image.height(); ++y) {
        const auto *row = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x)
            for (int c = 0; c < 3; ++c) {
                const auto val = row[x * 3 + (bgr ? 2 - c : c)] / 255.f;
                data[c * area + y * padded.width() + x] = normalize ? (val - mean[c]) / deviation[c] : val;
            }
    }
    return data;
}

QRect inkBox(const QImage &gray)
{
    int light = 0, dark = 255;
    for (int y = 0; y < gray.height(); ++y) {
        const auto *row = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); ++x) {
            light = qMax(light, int(row[x]));
            dark = qMin(dark, int(row[x]));
        }
    }
    if (light - dark < 18) return {};
    const int threshold = dark + (light - dark) * 200 / 255;
    int left = gray.width(), top = gray.height(), right = -1, bottom = -1;
    for (int y = 0; y < gray.height(); ++y) {
        const auto *row = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); ++x) if (row[x] < threshold) {
            left = qMin(left, x); right = qMax(right, x);
            top = qMin(top, y); bottom = qMax(bottom, y);
        }
    }
    return QRect(QPoint(left, top), QPoint(right, bottom));
}

std::vector<float> formulaPixels(const QImage &source)
{
    auto image = source.convertToFormat(QImage::Format_Grayscale8);
    const auto ink = inkBox(image);
    if (ink.width() < 3 || ink.height() < 3) throw BookLoadError(uiTr("请框选清晰的单个公式"));
    image = image.copy(ink).scaled(384, 384, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const int x0 = (384 - image.width()) / 2, y0 = (384 - image.height()) / 2;
    std::vector<float> data(384 * 384, -.7931f / .1738f);
    for (int y = 0; y < image.height(); ++y) {
        const auto *row = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x)
            data[384 * (y0 + y) + x0 + x] = (row[x] / 255.f - .7931f) / .1738f;
    }
    return data;
}

QList<QByteArray> vocabulary()
{
    QFile file(path(QStringLiteral("tokenizer.json")));
    check(file.size() < (8 << 20) && file.open(QFile::ReadOnly));
    const auto vocab = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("model"))
        .toObject().value(QStringLiteral("vocab")).toObject();
    check(vocab.size() == 50000);
    // Inverse of the ByteLevel tokenizer's reversible byte-to-Unicode mapping.
    std::array<int, 512> bytes;
    bytes.fill(-1);
    int next = 256;
    for (int b = 0; b < 256; ++b) {
        const bool visible = (b >= 33 && b <= 126) || (b >= 161 && b <= 172) || b >= 174;
        bytes[visible ? b : next++] = b;
    }
    QList<QByteArray> result(vocab.size());
    for (auto it = vocab.begin(); it != vocab.end(); ++it) {
        const int id = it.value().toInt(-1);
        check(id >= 0 && id < result.size());
        if (id < 23) continue;
        for (QChar c : it.key()) {
            auto n = c.unicode();
            check(n < bytes.size() && bytes[n] >= 0);
            result[id].append(char(bytes[n]));
        }
    }
    return result;
}
} // namespace

struct OcrStructure::Impl {
    Network orientation, layout, table, encoder, decoder, unwarp;
    QList<QByteArray> tokens;
};

bool OcrStructure::available(const QString &part)
{
    if (part == u"formula")
        return QFileInfo(path(QStringLiteral("tokenizer.json"))).isFile()
            && QFileInfo(path(QStringLiteral("encoder.onnx"))).isFile()
            && QFileInfo(path(QStringLiteral("decoder.onnx"))).isFile();
    return QFileInfo(path(part + QStringLiteral(".onnx"))).isFile();
}

int OcrStructure::orientation(const QImage &input)
{
    const auto source = input.scaled(256, 256, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    const auto crop = source.copy((source.width()-224)/2, (source.height()-224)/2, 224, 224);
    auto pixels = planes(crop, crop.size(), true, false);
    Tensors in;
    in.push_back(tensor(pixels.data(), pixels.size(), {1,3,224,224}));
    const auto out = d->orientation.run(QStringLiteral("orientation"), in);
    check(shape(out[0]) == Dims{1,4});
    const auto begin = out[0].GetTensorData<float>();
    const auto best = std::max_element(begin, begin + 4);
    return *best > .90f ? int(best - begin) * 90 : 0;
}

QList<OcrRegion> OcrStructure::regions(const QImage &image)
{
    const auto input = image.scaled(800, 800, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    auto pixels = planes(input, input.size(), false, false);
    float size[] = {800, 800}, scale[] = {1, 1};
    Tensors in;
    in.push_back(tensor(size, 2, {1,2}));
    in.push_back(tensor(pixels.data(), pixels.size(), {1,3,800,800}));
    in.push_back(tensor(scale, 2, {1,2}));
    const auto out = d->layout.run(QStringLiteral("layout"), in);
    const auto dims = shape(out[0]);
    check(dims.size() == 2 && dims[1] == 7 && dims[0] <= 1000);
    QList<OcrRegion> found;
    const auto *data = out[0].GetTensorData<float>();
    for (int i = 0; i < dims[0]; ++i) {
        const auto *p = data + i * 7;
        if (!std::all_of(p, p+7, [](float x) { return std::isfinite(x); }) ||
            p[0] < 0 || p[0] >= 25 || p[1] < .48f) continue;
        const auto box = QRectF(p[2]/800., p[3]/800., (p[4]-p[2])/800., (p[5]-p[3])/800.)
                         .intersected(QRectF(0,0,1,1));
        if (!box.isEmpty()) found.append({int(p[0]), p[6], p[1], box});
    }
    std::stable_sort(found.begin(), found.end(), [](const OcrRegion &a, const OcrRegion &b) {
        return a.confidence > b.confidence;
    });
    const auto area = [](const QRectF &r) { return r.width()*r.height(); };
    QList<OcrRegion> distinct;
    for (const auto &region : std::as_const(found)) {
        const bool duplicate = std::any_of(distinct.cbegin(), distinct.cend(), [&](const auto &other) {
            const auto intersection = area(region.box.intersected(other.box));
            return intersection > (region.type == other.type ? .6 : .98) *
                (area(region.box)+area(other.box)-intersection);
        });
        if (!duplicate) distinct.append(region);
    }
    found = std::move(distinct);
    std::stable_sort(found.begin(), found.end(), [](const OcrRegion &a, const OcrRegion &b) {
        return a.order < b.order;
    });
    return found;
}

QString OcrStructure::formula(const QImage &image, const std::stop_token &stop)
{
    if (d->tokens.isEmpty()) d->tokens = vocabulary();
    auto pixels = formulaPixels(image);
    Tensors encoder;
    encoder.push_back(tensor(pixels.data(), pixels.size(), {1,1,384,384}));
    auto cross = d->encoder.run(QStringLiteral("encoder"), encoder, 2);
    check(shape(cross[0]) == Dims{2,1,16,144,24} && shape(cross[1]) == shape(cross[0]));
    int64_t ids[3]{};
    float unused = 0;
    Tensors inputs;
    inputs.push_back(tensor(ids, 3, {1,3}));
    inputs.push_back(tensor(&unused, 0, {2,1,16,0,24}));
    inputs.push_back(tensor(&unused, 0, {2,1,16,0,24}));
    inputs.push_back(std::move(cross[0]));
    inputs.push_back(std::move(cross[1]));
    QByteArray result;
    // The model predicts three tokens per step. Reuse both attention
    // caches. Never evaluate the generated TeX or pass it to a shell.
    for (int step = 0; step < 341; ++step) {
        if (stop.stop_requested()) return {};
        auto out = d->decoder.run(QStringLiteral("decoder"), inputs, 3);
        check(shape(out[0]) == Dims{1,3,50000});
        const auto *scores = out[0].GetTensorData<float>();
        for (auto &id : ids) {
            id = std::max_element(scores, scores + 50000) - scores;
            if (id == 2) return QString::fromUtf8(result).trimmed();
            result += d->tokens.at(id);
            scores += 50000;
        }
        inputs[1] = std::move(out[1]);
        inputs[2] = std::move(out[2]);
    }
    throw BookLoadError(uiTr("公式过长或解码未收敛，请缩小选区"));
}

QString OcrStructure::table(const QImage &image, const WordLayer &layer, QVariantList *grid)
{
    const auto scaled = image.scaled(488, 488, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    auto pixels = planes(scaled, {488,488}, true, true);
    Tensors in;
    in.push_back(tensor(pixels.data(), pixels.size(), {1,3,488,488}));
    const auto out = d->table.run(QStringLiteral("table"), in, 2);
    const auto dims = shape(out[1]);
    check(dims.size() == 3 && dims[0] == 1 && dims[1] <= 1024 && dims[2] == 50 &&
          shape(out[0]) == Dims{1,dims[1],8});
    const auto *locations = out[0].GetTensorData<float>();
    const auto *pred = out[1].GetTensorData<float>();
    struct Cell { QRectF box; int row, column, rows, columns; QString text; int last = -1; };
    QList<Cell> cells;
    int row = -1, col = 0, columns = 0;
    QVector<int> occupied(256);
    for (int i = 0; i < dims[1]; ++i) {
        const auto *p = pred + 50 * i;
        const auto token = std::max_element(p, p+50) - p;
        if (token == 49) break;
        if (token == 5) { ++row; col = 0; }
        // SLANet_plus merges a plain <td></td> into token 48. A spanned
        // cell starts with token 7 followed by colspan / rowspan attributes.
        if ((token != 7 && token != 48) || row < 0) continue;
        while (col < occupied.size() && occupied.at(col) > row) ++col;
        int rows = 1, width = 1;
        if (token == 7) for (int j = i + 1; j < qMin<int>(i+4, dims[1]); ++j) {
            const auto *next = pred + j * 50;
            const int tag = int(std::max_element(next, next+50) - next);
            if (tag >= 10 && tag <= 28) width = tag-8;
            else if (tag >= 29 && tag <= 47) rows = tag-27;
            else break;
        }
        check(col + width <= occupied.size() && row + rows <= 512);
        for (int c = col; c < col+width; ++c) check(occupied.at(c) <= row);
        for (int c = col; c < col+width; ++c) occupied[c] = row + rows;
        QPolygonF corners;
        for (int j = 0; j < 8; j += 2) {
            const auto *v = locations + i*8 + j;
            corners.append({v[0]*488./scaled.width(), v[1]*488./scaled.height()});
        }
        cells.append({corners.boundingRect().intersected(QRectF(0,0,1,1)), row, col, rows, width, {}});
        col += width;
        columns = qMax(columns, col);
    }
    if (cells.isEmpty() || layer.spans.isEmpty())
        throw BookLoadError(uiTr("未检测到表格内容，请完整框选一个表格"));
    for (const auto &span : layer.spans) {
        Cell *best = nullptr;
        double min = 1e9;
        for (auto &cell : cells) {
            const auto &box = cell.box;
            if (box.isEmpty()) continue;
            auto center = span.box.center();
            auto distance = QLineF(box.center(), center).length();
            if (box.contains(center)) distance -= 2;
            if (distance < min) { best = &cell; min = distance; }
        }
        if (!best) continue;
        if (best->last >= 0 && best->last != span.start) best->text.append(QLatin1Char(' '));
        best->text.append(QStringView(layer.text).mid(span.start, span.end-span.start));
        best->last = span.end;
    }
    QList<QStringList> output(row+1, QStringList(columns, QString()));
    if (grid) grid->clear();
    for (const auto &cell : cells) {
        output[cell.row][cell.column] = cell.text.simplified();
        if (grid) grid->append(QVariant(QVariantList{cell.row,cell.column,cell.rows,cell.columns,
                                                      output[cell.row][cell.column]}));
    }
    QStringList lines;
    for (const auto &values : output) lines.append(values.join(QLatin1Char('\t')));
    return lines.join(QLatin1Char('\n'));
}

void OcrStructure::extract(const QImage &image, const QList<OcrRegion> &regions, WordLayer &layer,
                           const std::stop_token &stop, int candidates)
{
    QElapsedTimer timer;
    timer.start();
    int remaining = candidates ? qBound(1,candidates,256) : int(regions.size());
    qsizetype budget = 192*1024;
    const bool noBody = layer.text.trimmed().isEmpty();
    const auto pixels = QTransform::fromScale(image.width(),image.height());
    for (int i = 0; i < regions.size() && i < layer.blocks.size(); ++i) {
        const auto &r = regions.at(i);
        if ((r.type != 5 && r.type != 21) || r.confidence < .55) continue;
        if (stop.stop_requested() || !remaining || budget <= 0 || (candidates && timer.elapsed() > 2500LL * candidates)) break;
        const auto crop = pixels.mapRect(r.box).toAlignedRect().adjusted(-5,-5,5,5).intersected(image.rect());
        if (crop.width() < 20 || crop.height() < 12) continue;
        auto block = layer.blocks.at(i).toMap();
        QString value;
        try {
            if (r.type == 5 && available(QStringLiteral("formula"))) {
                --remaining;
                value = formula(image.copy(crop),stop);
                if (value.isEmpty() || value.size() > 8192) continue;
                block.insert(QStringLiteral("latex"),value);
            } else if (r.type == 21 && available(QStringLiteral("table"))) {
                WordLayer local;
                local.text = layer.text;
                const QTransform toCrop(double(image.width())/crop.width(),0,0,double(image.height())/crop.height(),
                                        -double(crop.left())/crop.width(),-double(crop.top())/crop.height());
                for (auto span : std::as_const(layer.spans)) {
                    if (!r.box.contains(span.box.center())) continue;
                    span.box = toCrop.mapRect(span.box);
                    local.spans.append(span);
                }
                if (local.spans.isEmpty()) continue;
                --remaining;
                QVariantList cells;
                value = table(image.copy(crop),local,&cells);
                if (value.trimmed().isEmpty() || value.size() > 64000) continue;
                block.insert(QStringLiteral("cells"),cells);
                block.insert(QStringLiteral("tsv"),value);
            } else continue;
        } catch (const BookLoadError &) { continue; }
        catch (const Ort::Exception &) { continue; }
        // Keep raw OCR and coordinates. Only synthesize a range when a page
        // consists entirely of math that the line recognizer could not read.
        const auto bytes = QJsonDocument::fromVariant(block).toJson(QJsonDocument::Compact).size();
        if (bytes > budget) continue;
        budget -= bytes;
        if (noBody) {
            if (!layer.text.isEmpty()) layer.text += QLatin1Char('\n');
            const int start = layer.text.size();
            layer.text += value;
            block.insert(QStringLiteral("start"),start);
            block.insert(QStringLiteral("end"),int(layer.text.size()));
            layer.spans.append({start,int(layer.text.size()),r.box,false});
        }
        layer.blocks[i] = block;
    }
}

QImage OcrStructure::unwarp(const QImage &image)
{
    auto src = image;
    if (qMax(src.width(), src.height()) > 1920) src = src.scaled(1920, 1920, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (qMin(src.width(), src.height()) < 48) throw BookLoadError(uiTr("请框选更大的文档区域"));
    auto pixels = planes(src, src.size(), false, true);
    Tensors in;
    in.push_back(tensor(pixels.data(), pixels.size(), {1, 3, src.height(), src.width()}));
    const auto out = d->unwarp.run(QStringLiteral("unwarp"), in);
    const auto dims = shape(out[0]);
    check(dims.size() == 4 && dims[0] == 1 && dims[1] == 3 && dims[2] > 0 && dims[3] > 0 &&
          dims[2] <= 4096 && dims[3] <= 4096);
    const auto *data = out[0].GetTensorData<float>();
    QImage result(int(dims[3]), int(dims[2]), QImage::Format_RGB888);
    check(!result.isNull());
    const auto area = result.width()*result.height();
    for (int y = 0; y < result.height(); ++y) {
        auto *row = result.scanLine(y);
        for (int x = 0; x < result.width(); ++x) for (int k = 0; k < 3; ++k)
            *row++ = uchar(qBound(0.f, 255.f*data[(2-k)*area+y*result.width()+x], 255.f));
    }
    return result;
}
#else
struct OcrStructure::Impl {};
bool OcrStructure::available(const QString &) { return false; }
int OcrStructure::orientation(const QImage &) { return 0; }
QList<OcrRegion> OcrStructure::regions(const QImage &) { return {}; }
QString OcrStructure::formula(const QImage &, const std::stop_token &) { return {}; }
QString OcrStructure::table(const QImage &, const WordLayer &, QVariantList *) { return {}; }
void OcrStructure::extract(const QImage &, const QList<OcrRegion> &, WordLayer &, const std::stop_token &, int) {}
QImage OcrStructure::unwarp(const QImage &) { return {}; }
#endif
OcrStructure::OcrStructure() : d(std::make_unique<Impl>()) {}
OcrStructure::~OcrStructure() = default;
} // namespace mread

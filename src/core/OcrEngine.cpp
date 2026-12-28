#include "core/UiText.h"
#include "OcrEngine.h"
#include "PdfReadSession.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QRegularExpression>
#include <QTransform>
#include <QThread>
#include <QtMath>
#include <array>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <future>
#include <optional>
#include <utility>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <numeric>
#include <vector>
#include "OcrRuntime.h"
#include "OcrStructure.h"

namespace mread {

bool OcrEngine::needsRecognition(const QString &nativeText)
{
    // Scanners and digitization services often add a searchable page number
    // over a full-page bitmap. Do not mistake that folio for the page body.
    const auto text = nativeText.trimmed();
    if (text.isEmpty()) return true;
    if (text.size() > 28) return false;
    static const QRegularExpression folio(
        QStringLiteral(R"(^(?:[-–—·]?\s*(?:page\s*)?\d{1,5}(?:\s*(?:/|of)\s*\d{1,5})?\s*[-–—·]?|第\s*\d{1,5}\s*页)$)"),
        QRegularExpression::CaseInsensitiveOption);
    return folio.match(text).hasMatch();
}

template<typename Document>
static bool pageNeedsRecognition(Document &pdf, int page)
{
    const auto selection = pdf.getAllText(page);
    const auto text = selection.text().trimmed();
    if (OcrEngine::needsRecognition(text)) return true;
    if (text.size() > 512) return false;
    // Searchable headers and footers often coexist with a scanned body.
    const auto size = pdf.pagePointSize(page);
    if (size.isEmpty()) return false;
    const QRectF body(0, size.height()*.15, size.width(), size.height()*.70);
    auto bounds = selection.bounds();
    if (bounds.isEmpty()) bounds = pdf.getSelectionAtIndex(page,0,int(selection.text().size())).bounds();
    if (bounds.isEmpty()) return false;
    for (const auto &polygon : bounds)
        if (body.intersects(polygon.boundingRect())) return false;
    return true;
}

bool OcrEngine::needsRecognition(QPdfDocument &pdf, int page) { return pageNeedsRecognition(pdf,page); }
bool OcrEngine::needsRecognition(PdfReadSession &pdf, int page) { return pageNeedsRecognition(pdf,page); }

#ifdef MOREAD_HAS_OCR
namespace ocr {
QString asset(const QString &part)
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/ocr/") + part;
}
void ensure(bool test, const QString &message)
{
    if (!test) throw BookLoadError(message);
}

// Resolve ONNX only when OCR is requested. A reduced installation can still
// open ordinary documents if the optional runtime is unavailable.
QLibrary &runtime()
{
    static QLibrary cpu(asset(QStringLiteral("onnxruntime.dll")));
    static QLibrary provider(asset(QStringLiteral("dml/onnxruntime.dll")));
    static QLibrary *selected = [] {
        if (OcrEngine::directMLAvailable()) {
            provider.setLoadHints(QLibrary::PreventUnloadHint);
            if (provider.load()) return &provider;
        }
        cpu.setLoadHints(QLibrary::PreventUnloadHint);
        return &cpu;
    }();
    return *selected;
}

Ort::Env &environment()
{
    static const bool ready = [] {
        auto &library = runtime();
        const auto api = reinterpret_cast<decltype(&OrtGetApiBase)>(library.resolve("OrtGetApiBase"));
        ensure(api && api()->GetApi(ORT_API_VERSION), uiTr("无法初始化 ONNX Runtime，请检查 ocr 目录"));
        Ort::InitApi(api()->GetApi(ORT_API_VERSION));
        return true;
    }();
    Q_UNUSED(ready)
    static Ort::Env env = [] {
        Ort::Env local(ORT_LOGGING_LEVEL_ERROR, "MoRead");
        local.DisableTelemetryEvents();
        return local;
    }();
    return env;
}

Ort::SessionOptions options(int threads, bool directML)
{
    Ort::SessionOptions settings;
    settings.SetIntraOpNumThreads(threads);
    settings.SetInterOpNumThreads(1);
    settings.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    settings.AddConfigEntry("session.intra_op.allow_spinning", "0");
    settings.DisableCpuMemArena();
    settings.DisableMemPattern();
    if (directML) {
        static QLibrary dml(asset(QStringLiteral("dml/DirectML.dll")));
        dml.setLoadHints(QLibrary::PreventUnloadHint);
        using Append = OrtStatus *(ORT_API_CALL *)(OrtSessionOptions *, int);
        const auto append = reinterpret_cast<Append>(runtime().resolve("OrtSessionOptionsAppendExecutionProvider_DML"));
        ensure(append && dml.load(), uiTr("DirectML 运行库不可用"));
        settings.SetExecutionMode(ORT_SEQUENTIAL);
        Ort::ThrowOnError(append(settings, 0));
    }
    return settings;
}
} // namespace ocr
namespace {
using ocr::asset;
using ocr::ensure;

struct Model {
    Ort::Session session{nullptr};
    std::string input, output;
    Model(const QString &filename, bool gpu) {
        auto &env = ocr::environment();
        auto options = ocr::options(qBound(1, QThread::idealThreadCount() / 3, 3), gpu);
        const auto path = asset(filename).toStdWString();
        session = Ort::Session(env, path.c_str(), options);
        Ort::AllocatorWithDefaultOptions alloc;
        ensure(session.GetInputCount() == 1 && session.GetOutputCount() > 0, uiTr("OCR 模型接口不匹配"));
        input = session.GetInputNameAllocated(0, alloc).get();
        output = session.GetOutputNameAllocated(0, alloc).get();
    }
    Ort::Value run(const QList<QImage> &batch, int paddedWidth, int height) {
        const size_t area = size_t(paddedWidth) * height;
        std::vector<float> pixels(3 * area * batch.size(), 0);
        for (qsizetype i = 0; i < batch.size(); ++i) {
            const auto img = batch.at(i).convertToFormat(QImage::Format_RGB888);
            ensure(!img.isNull() && img.width() <= paddedWidth && img.height() == height, uiTr("文字识别图像缩放失败"));
            for (int y = 0; y < height; ++y) {
                const auto *row = img.constScanLine(y);
                for (int x = 0; x < img.width(); ++x) {
                    auto *dst = pixels.data() + 3 * area * i + size_t(y) * paddedWidth + x;
                    for (int channel = 0; channel < 3; ++channel)
                        dst[channel * area] = row[x * 3 + 2 - channel] * (1.f / 127.5f) - 1;
                }
            }
        }
        const std::array<int64_t, 4> shape{batch.size(), 3, height, paddedWidth};
        auto info = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        auto value = Ort::Value::CreateTensor<float>(info, pixels.data(), pixels.size(), shape.data(), shape.size());
        const char *in = input.c_str(), *out = output.c_str();
        auto result = session.Run(Ort::RunOptions{nullptr}, &in, &value, 1, &out, 1);
        ensure(result.at(0).IsTensor(), uiTr("无效的 OCR 结果"));
        return std::move(result.front());
    }
};

struct Line {
    QRectF bounds;             // normalized on the original page
    QPolygonF polygon;         // in unscaled source pixels, ordered along text
    bool vertical = false;
    int region = -1;
    double length = 0, height = 0;
};

Line makeLine(const std::vector<int> &component, int width, int height, const QSize &source)
{
    double sx = 0, sy = 0, xx = 0, yy = 0, xy = 0;
    for (auto index : component) {
        double x = index % width, y = index / width;
        sx += x; sy += y; xx += x*x; yy += y*y; xy += x*y;
    }
    const auto n = double(component.size());
    const double covariance = xy - sx * sy/n;
    const double varX = xx - sx * sx/n, varY = yy - sy * sy/n;
    double angle = .5 * std::atan2(2*covariance, varX - varY);
    // Near-square blobs have an unstable PCA angle. Keep upright characters
    // horizontal, and preserve normal top-to-bottom order for vertical text.
    if (varY < varX*2.1 && varX < varY*2.1) angle = 0;
    if (angle < -(std::numbers::pi/4)) angle += std::numbers::pi;
    if (std::abs(angle) < .025) angle = 0;
    if (std::abs(angle - (std::numbers::pi/2)) < .04) angle = (std::numbers::pi/2);
    const double a = std::cos(angle), b = std::sin(angle);
    double u0 = 1e9, u1 = -1e9, v0 = 1e9, v1 = -1e9;
    for (auto index : component) {
        const int x = index % width, y = index / width;
        const auto u = x*a + y*b, v = -x*b + y*a;
        u0 = std::min(u0, u); u1 = std::max(u1, u);
        v0 = std::min(v0, v); v1 = std::max(v1, v);
    }
    const double w = u1-u0+1, h = v1-v0+1;
    if (w < 4 || h < 3) return {};
    const auto pad = .77 * w * h / (w + h);
    u0 -= pad; u1 += pad + 1; v0 -= pad; v1 += pad + 1;
    const auto point = [&](double u, double v) {
        return QPointF((a*u-b*v) * source.width()/width, (b*u+a*v) * source.height()/height);
    };
    Line line;
    line.polygon = {point(u0,v0), point(u1,v0), point(u1,v1), point(u0,v1)};
    line.length = QLineF(line.polygon[0], line.polygon[1]).length();
    line.height = QLineF(line.polygon[0], line.polygon[3]).length();
    line.vertical = b > .72 && w > h*1.4;
    const auto scale = QTransform::fromScale(1. / source.width(), 1. / source.height());
    line.bounds = scale.map(line.polygon).boundingRect().intersected(QRectF(0,0,1,1));
    return line;
}

QList<Line> regions(const float *map, int width, int height, const QSize &source, const std::stop_token &stop)
{
    const int area = width*height;
    std::vector<uchar> open(area, 0);
    for (int i = 0; i < area; ++i) open[i] = map[i] > .30f;
    std::vector<int> points;
    QList<Line> lines;
    for (int i = 0; i < area && !stop.stop_requested(); ++i) {
        if (!open[i]) continue;
        open[i] = 0;
        points.clear();
        points.push_back(i);
        double sum = 0;
        for (size_t k = 0; k < points.size(); ++k) {
            const int pos = points[k], x = pos % width, y = pos / width;
            sum += map[pos];
            for (int row = qMax(0,y-1); row <= qMin(height-1,y+1); ++row) {
                for (int col = qMax(0,x-1); col <= qMin(width-1,x+1); ++col) {
                    const int j = row * width + col;
                    if (!open[j]) continue;
                    open[j] = 0;
                    points.push_back(j);
                }
            }
        }
        if (points.size() < 12 || sum < .52 * points.size()) continue;
        auto line = makeLine(points, width, height, source);
        if (line.bounds.isEmpty() || line.length < 5 || line.height < 4) continue;
        lines.append(std::move(line));
        ensure(lines.size() <= 1500, uiTr("页面中候选文字过多，请框选其中一部分"));
    }
    // Group in reading order. A predominantly vertical page is read in
    // right-to-left columns. Inline groups on horizontal lines run left first.
    const bool vertical = std::count_if(lines.cbegin(), lines.cend(), [](const Line &l){ return l.vertical; }) * 2 > lines.size();
    const auto key = [&](const Line &l) { return vertical ? 1 - l.bounds.right() : l.bounds.top(); };
    std::stable_sort(lines.begin(), lines.end(), [&](const Line &a, const Line &b) { return key(a) < key(b); });
    for (qsizetype first = 0; first < lines.size();) {
        const auto &anchor = lines.at(first);
        qsizetype last = first + 1;
        const auto limit = .42 * (vertical ? anchor.bounds.width() : anchor.bounds.height());
        while (last < lines.size() && key(lines.at(last)) - key(anchor) <= limit) ++last;
        std::stable_sort(lines.begin() + first, lines.begin() + last, [vertical](const Line &a, const Line &b) {
            return vertical ? a.bounds.top() < b.bounds.top() : a.bounds.left() < b.bounds.left();
        });
        first = last;
    }
    if (vertical || lines.size() < 2) return lines;

    // A detector may report each English word separately. Reconstruct a
    // shared baseline before recognition, preserving the context (and spaces)
    // of the printed line. Never stretch across a gutter or rotate a caption.
    QList<Line> rows;
    rows.reserve(lines.size());
    const auto level = [](const Line &item) {
        return !item.vertical && qAbs(item.polygon[1].y() - item.polygon[0].y()) < .17 * item.height;
    };
    const auto normalized = QTransform::fromScale(1. / source.width(), 1. / source.height());
    for (const auto &line : std::as_const(lines)) {
        if (!rows.isEmpty() && level(line) && level(rows.last())) {
            auto &last = rows.last();
            const auto a = last.polygon.boundingRect(), b = line.polygon.boundingRect();
            const double gap = b.left() - a.right(), h = qMin(a.height(), b.height());
            const auto joined = a.united(b);
            if (gap < h * 1.08 && gap > -h && qAbs(a.center().y() - b.center().y()) < h * .33
                && joined.height() <= h * 1.63 && joined.width() < 33 * joined.height()) {
                last.polygon = {joined.topLeft(), joined.topRight(), joined.bottomRight(), joined.bottomLeft()};
                last.length = joined.width();
                last.height = joined.height();
                last.bounds = normalized.mapRect(joined).intersected(QRectF(0,0,1,1));
                continue;
            }
        }
        rows.append(line);
    }
    return rows;
}

// Repeated parallel text baselines are sometimes classified together as
// a single block. Keep spanning headings and footers above/below the
// columns, and avoid splitting identified tables or vertical writing.
void refineColumns(QList<OcrRegion> &regions, const QList<Line> &lines)
{
    if (lines.size() < 8 || std::any_of(regions.cbegin(), regions.cend(),
            [](const auto &r) { return r.type == 21 || r.type == 3; })) return;
    int best = 0;
    double gutter = 0;
    for (int percent = 23; percent <= 77; ++percent) {
        const double x = percent * .01;
        int left = 0, right = 0, across = 0;
        double l0 = 1, l1 = 0, r0 = 1, r1 = 0;
        for (const auto &line : lines) {
            const auto b = line.bounds;
            if (b.right() <= x-.016) {
                ++left; l0 = qMin(l0,b.top()); l1 = qMax(l1,b.bottom());
            } else if (b.left() >= x+.016) {
                ++right; r0 = qMin(r0,b.top()); r1 = qMax(r1,b.bottom());
            } else ++across;
        }
        if (qMin(left,right)<4 || across > lines.size()*.16 ||
            qMin(l1,r1) - qMax(l0,r0) < .2) continue;
        int score = qMin(left,right)*10 - across*12 - qAbs(percent-50);
        if (score > best) { best = score; gutter = x; }
    }
    if (!best) return;
    int nLeft = 0, nRight = 0;
    for (const auto &r : regions) {
        if (r.box.height() < .12) continue;
        if (r.box.right() < gutter+.01) ++nLeft;
        if (r.box.left() > gutter-.01) ++nRight;
    }
    if (nLeft && nRight) return; // model already assigns order to both columns
    QRectF left, right;
    QList<OcrRegion> ordered;
    auto flush = [&] {
        for (const auto &box : {left, right})
            if (!box.isEmpty()) ordered.append({22, float(ordered.size()), 0, box});
        left = right = {};
    };
    for (const auto &line : lines) {
        const auto &b = line.bounds;
        if (b.right() <= gutter) left |= b;
        else if (b.left() >= gutter) right |= b;
        else {
            flush();
            int type = 22;
            float confidence = 0;
            for (const auto &r : regions) if (r.box.contains(b.center()) && r.confidence > confidence) {
                type = r.type;
                confidence = r.confidence;
            }
            ordered.append({type, float(ordered.size()), confidence, b});
        }
    }
    flush();
    if (ordered.size() >= 2) regions = std::move(ordered);
}

QImage straighten(const Line &line, const QImage &original)
{
    const int h = 48, w = qBound(8, qRound(h*line.length / line.height), 1792);
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(Qt::white);
    QTransform matrix;
    if (!QTransform::quadToQuad(line.polygon, QPolygonF{{0, 0}, {double(w), 0}, {double(w), double(h)}, {0, double(h)}}, matrix)) return {};
    QPainter painter(&img);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setTransform(matrix);
    painter.drawImage(QPoint(0,0), original);
    return img;
}

struct Glyph { QString text; int step; float score; };
struct Prediction {
    QList<Glyph> symbols;
    double score = 0;
    double steps = 0;
    bool reversed = false;
};

void appendLine(WordLayer &out, const Line &line, const Prediction &pred, const QSize &source)
{
    if (pred.symbols.isEmpty() || pred.score < .48) return;
    if (!out.text.isEmpty()) out.text += QLatin1Char('\n');
    const auto &p = line.polygon;
    auto point = [&](double u, double v) {
        if (pred.reversed) { u = 1-u; v = 1-v; }
        const auto at = p[0] + u * (p[1]-p[0]) + v * (p[3]-p[0]);
        return QPointF(at.x()/source.width(), at.y()/source.height());
    };
    const auto &symbols = pred.symbols;
    const auto boundary = [&](int at) {
        if (at <= 0) return qMax(.0, (symbols.first().step + .5 - .6 * pred.steps / symbols.size()) / pred.steps);
        if (at >= symbols.size()) return qMin(1., (symbols.last().step + .5 + .65 * pred.steps / symbols.size()) / pred.steps);
        return qBound(.0, (symbols[at-1].step + symbols[at].step + 1.) / (2*pred.steps), 1.);
    };
    int start = 0;
    while (start < symbols.size()) {
        int end = start + 1;
        const auto groupable = [](const Glyph &g) {
            if (g.text.isEmpty()) return false;
            const auto c = g.text.front();
            return c.isDigit() || c.script() == QChar::Script_Latin || c == QLatin1Char('\'') || c == QLatin1Char('-');
        };
        if (!line.vertical && groupable(symbols.at(start)))
            while (end < symbols.size() && groupable(symbols.at(end))) ++end;
        const auto a = boundary(start), b = boundary(end);
        const auto begin = int(out.text.size());
        for (int k = start; k < end; ++k) out.text += symbols[k].text;
        const auto box = QPolygonF{point(a,.1),point(a,.9),point(b,.1),point(b,.9)}
                             .boundingRect().intersected(QRectF(0,0,1,1));
        if (!box.isEmpty() && !QStringView(out.text).mid(begin).trimmed().isEmpty())
            out.spans.append({begin, int(out.text.size()), box, line.vertical});
        if (out.uncertain.size() < 4096 && !box.isEmpty()) {
            double score = 0;
            for (int k=start; k<end; ++k) score += symbols[k].score;
            score /= (end-start);
            if (score < .82 && !QStringView(out.text).mid(begin).trimmed().isEmpty())
                out.uncertain.append(QVariant(QVariantList{begin,int(out.text.size()),qRound(100*score)}));
        }
        start = end;
    }
}
} // namespace

struct OcrEngine::Impl {
    Model detector, recognizer;
    OcrStructure structure;
    bool gpu, layout, orient, english, handwriting, quantized;
    QStringList alphabet;
    Impl(bool english, bool gpu, bool layout, bool orient, bool handwriting, bool quantized = false)
        : detector(QStringLiteral("det.onnx"), gpu),
          recognizer(handwriting ? QStringLiteral("structure/handwriting.onnx") :
                     (quantized ? QStringLiteral("int8/") : QString()) +
                     (english ? QStringLiteral("en_rec.onnx") : QStringLiteral("rec.onnx")), gpu),
          gpu(gpu), layout(layout), orient(orient), english(english && !handwriting), handwriting(handwriting), quantized(quantized) {
        if (this->english) {
            Ort::AllocatorWithDefaultOptions alloc;
            auto metadata = recognizer.session.GetModelMetadata();
            auto chars = metadata.LookupCustomMetadataMapAllocated("character", alloc);
            ensure(chars && chars.get()[0], uiTr("英文模型缺少字符表"));
            alphabet = QString::fromUtf8(chars.get()).split(QLatin1Char('\n'));
            if (alphabet.last().isEmpty()) alphabet.removeLast();
            alphabet.prepend(QString());
            alphabet.append(QStringLiteral(" "));
            return;
        }
        QFile input(asset(QStringLiteral("ppocrv5_dict.txt")));
        ensure(input.open(QFile::ReadOnly), uiTr("无法读取 OCR 字符表"));
        alphabet << QString();
        while (!input.atEnd()) {
            auto row = input.readLine();
            while (row.endsWith('\n') || row.endsWith('\r')) row.chop(1);
            alphabet.append(QString::fromUtf8(row));
        }
        alphabet << QStringLiteral(" ");
    }

    Prediction decode(const float *scores, const std::vector<int64_t> &shape, int w, int pad) {
        Prediction result;
        result.steps = double(shape[1]) * w / pad;
        int last = -1;
        for (int step = 0; step < shape[1]; ++step) {
            const auto *row = scores + step*shape[2];
            const auto best = std::max_element(row, row + shape[2]);
            const int symbol = int(best - row);
            if (symbol && symbol != last && step < result.steps + .5) {
                result.symbols.append(Glyph{alphabet.at(symbol), step, *best});
                result.score += *best;
            }
            last = symbol;
        }
        if (!result.symbols.isEmpty()) result.score /= result.symbols.size();
        // Blank margins can be predicted as leading or trailing space.
        while (!result.symbols.isEmpty() && result.symbols.first().text.trimmed().isEmpty()) result.symbols.removeFirst();
        while (!result.symbols.isEmpty() && result.symbols.last().text.trimmed().isEmpty()) result.symbols.removeLast();
        return result;
    }

    QList<Prediction> predict(const QList<QImage> &images) {
        int pad = 320;
        for (const auto &img : images) pad = qMax(pad, ((img.width()+31)/32)*32);
        auto tensor = recognizer.run(images, pad, 48);
        const auto shape = tensor.GetTensorTypeAndShapeInfo().GetShape();
        ensure(shape.size() == 3 && shape[0] == images.size() && shape[1] > 0 && shape[1] <= 4096 && shape[2] == alphabet.size(),
               uiTr("PP-OCRv5 识别模型与字符表不匹配"));
        const auto *scores = tensor.GetTensorData<float>();
        QList<Prediction> predictions;
        for (const auto &img : images) {
            predictions.append(decode(scores, shape, img.width(), pad));
            scores += shape[1] * shape[2];
        }
        return predictions;
    }

    struct Detected {
        QImage original, upright;
        QList<Line> lines;
        int degrees = 0, detail = 0;
    };
    std::optional<Detected> prepared;

    Detected detect(const QImage &original, int detail, const std::stop_token &stop, bool page) {
        if (stop.stop_requested()) return {};
        int degrees = 0;
        if (page && orient && OcrStructure::available(QStringLiteral("orientation")) &&
            qMin(original.width(), original.height()) > 256 &&
            qMax(original.width(), original.height()) <= 3*qMin(original.width(), original.height()))
            degrees = structure.orientation(original);
        const auto image = degrees ? original.transformed(QTransform().rotate(-degrees)) : original;
        ensure(!image.isNull(), uiTr("没有可识别的页面图像"));
        const int side = detail == 0 ? 896 : detail == 2 ? 1792 : 1280;
        const auto factor = qMin(2., double(side) / qMax(image.width(), image.height()));
        const int w = qMax(32, 32*qRound(image.width()*factor/32));
        const int h = qMax(32, 32*qRound(image.height()*factor/32));
        auto src = image;
        if (src.hasAlphaChannel()) {
            src = QImage(image.size(), QImage::Format_RGB32);
            src.fill(Qt::white);
            QPainter painter(&src);
            painter.drawImage(QPoint(), image);
        }
        if (stop.stop_requested()) return {};
        auto output = detector.run({src.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)}, w, h);
        const auto shape = output.GetTensorTypeAndShapeInfo().GetShape();
        ensure(shape.size() == 4 && shape[0] == 1 && shape[1] == 1 && shape[2] > 0 && shape[3] > 0
               && shape[2] <= 2048 && shape[3] <= 2048, uiTr("PP-OCRv5 检测模型输出不匹配"));
        auto lines = regions(output.GetTensorData<float>(), int(shape[3]), int(shape[2]), src.size(), stop);
        if (lines.isEmpty() && image.width() >= image.height()*2 && image.height() <= 240 && image.height() >= 10) {
            Line one;
            one.length = image.width(); one.height = image.height();
            one.bounds = QRectF(0,0,1,1);
            one.polygon = QPolygonF(QRectF(image.rect())).mid(0,4);
            lines.append(one);
        }
        return {original, src, std::move(lines), degrees, detail};
    }

    WordLayer process(const QImage &original, int detail, const std::stop_token &stop, bool page = true,
                      const QImage &next = {}, const std::stop_token &prefetch = {}, bool extract = false, int candidates = 8) {
        // The shared image is held until consumed. Reuse only that exact
        // immutable raster, never another page of the same size.
        auto pending = std::exchange(prepared, std::nullopt);
        const bool reuse = page && pending && pending->detail == detail &&
            pending->original.constBits() == original.constBits() && pending->original.size() == original.size() &&
            pending->original.format() == original.format() && pending->original.bytesPerLine() == original.bytesPerLine();
        auto data = reuse ? std::move(*pending) : detect(original, detail, stop, page);
        pending.reset();
        if (stop.stop_requested()) return {};
        const auto &src = data.upright;
        auto &lines = data.lines;
        const auto degrees = data.degrees;
        // Exactly one speculative detector call. It never touches the document,
        // the database, the recognizer or a shared DirectML session. Joining
        // before leaving the slot keeps foreground/translation quotas exact.
        std::future<Detected> following;
        std::stop_source speculative(std::nostopstate);
        if (page && !gpu && !next.isNull() && !prefetch.stop_requested() && OcrEngine::pipelineAvailable())
            speculative = std::stop_source();
        const auto cancel = [&speculative] { speculative.request_stop(); };
        std::stop_callback cancelled(stop, cancel);
        std::stop_callback interrupted(prefetch, cancel);
        if (speculative.stop_possible() && !speculative.stop_requested()) {
            try {
                following = std::async(std::launch::async, [this,next,detail,token=speculative.get_token()] {
                    return detect(next,detail,token,true);
                });
            } catch (const std::system_error &) {}
        }
        WordLayer layer;
        layer.rotation = degrees;
        const auto projection = QImage::trueMatrix(QTransform().rotate(degrees), 1, 1);
        QList<OcrRegion> blocks;
        const bool vertical = std::count_if(lines.cbegin(), lines.cend(), [](const Line &l) { return l.vertical; }) * 2 > lines.size();
        // Layout detection and line recognition have independent sessions.
        // On machines with capacity, overlap them within the same page slot.
        // Each session has at most three intra-op threads and no spin waits.
        const bool analyze = page && layout && !vertical && (extract || !lines.isEmpty()) && !stop.stop_requested();
        const bool model = analyze && OcrStructure::available(QStringLiteral("layout"));
        std::future<QList<OcrRegion>> analysis;
        if (model && !following.valid() && QThread::idealThreadCount() >= 8) {
            try {
                analysis = std::async(std::launch::async, [this, src, stop] {
                    return stop.stop_requested() ? QList<OcrRegion>() : structure.regions(src);
                });
            } catch (const std::system_error &) { /* Use the current thread instead. */ }
        }
        // Bound total output logits per call. A Chinese recognition step has
        // over 18,000 classes. Group similar widths and restore reading order.
        QList<int> order;
        QList<Prediction> decoded(lines.size());
        for (int i = 0; i < lines.size(); ++i) order.append(i);
        auto width = [&](int i) { return qBound(8, qRound(48*lines[i].length/lines[i].height), 1792); };
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return width(a) < width(b); });
        for (int pos = 0; pos < order.size();) {
            if (stop.stop_requested()) return {};
            QList<QImage> images;
            QList<int> indices;
            const int startWidth = qMax(320, width(order[pos]));
            do {
                const auto i = order[pos++];
                const auto crop = straighten(lines[i], src);
                if (!crop.isNull()) { indices.append(i); images.append(crop); }
            } while (pos < order.size() && images.size() < (handwriting ? 3 : 6) && width(order[pos]) <= startWidth * 1.3 &&
                     (images.size()+1)*qMax(320, width(order[pos])) <= 2688);
            if (images.isEmpty()) continue;
            auto batch = predict(images);
            for (int j = 0; j < images.size(); ++j) {
                const auto index = indices[j];
                auto &pred = batch[j];
                if (pred.score < .63 && (lines[index].vertical || detail == 2) && !stop.stop_requested()) {
                    auto alt = predict({images[j].transformed(QTransform().rotate(180))}).first();
                    if (alt.score > pred.score + .08) { pred = alt; pred.reversed = true; }
                }
                decoded[index] = std::move(pred);
            }
        }
        std::iota(order.begin(), order.end(), 0);
        if (following.valid()) {
            try {
                auto upcoming = following.get();
                if (!speculative.stop_requested() && !upcoming.original.isNull()) prepared = std::move(upcoming);
            } catch (const std::exception &) {
                // A speculative failure must not discard the page just read.
                // The next page will report its own errors when scheduled.
            }
        }
        if (analyze && !stop.stop_requested()) {
            if (model) {
                try { blocks = analysis.valid() ? analysis.get() : structure.regions(src); }
                catch (const Ort::Exception &) { /* Retain geometric reading order. */ }
                catch (const BookLoadError &) { /* Optional layout data is unavailable. */ }
            }
            refineColumns(blocks, lines);
            for (const auto &block : blocks) {
                const auto box = projection.mapRect(block.box);
                layer.blocks.append(QVariantMap{{QStringLiteral("type"), block.label()}, {QStringLiteral("x"), box.x()},
                    {QStringLiteral("y"), box.y()}, {QStringLiteral("w"), box.width()}, {QStringLiteral("h"), box.height()},
                    {QStringLiteral("confidence"), block.confidence}});
            }
            for (auto &line : lines) {
                double best = 0;
                for (int i = 0; i < blocks.size(); ++i) {
                    const auto &r = blocks.at(i);
                    const auto box = line.bounds.intersected(r.box);
                    if (box.isEmpty()) continue;
                    const auto overlap = box.width()*box.height() / (line.bounds.width()*line.bounds.height());
                    const auto score = overlap + (r.box.contains(line.bounds.center()) ? .4 : 0) + r.confidence*.1;
                    if (overlap > .24 && score > best) { best = score; line.region = i; }
                }
            }
            // Anchor unclassified lines to their nearest row. The model's
            // learned order determines when a reader crosses a column gutter.
            if (!blocks.isEmpty()) {
                for (auto &line : lines) if (line.region < 0) {
                    double best = 1e6;
                    for (int i = 0; i < blocks.size(); ++i) {
                        const double dist = QLineF(blocks.at(i).box.center(), line.bounds.center()).length();
                        if (dist < best) { best = dist; line.region = i; }
                    }
                }
                std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
                    return lines.at(a).region < lines.at(b).region;
                });
            }
        }
        for (const int i : std::as_const(order)) {
            if (stop.stop_requested()) return {};
            const auto &line = lines.at(i);
            if (handwriting && decoded.at(i).symbols.size() == 1 &&
                decoded.at(i).symbols.front().text == u"-") {
                // Pen crossbars can form a second, nested detector box.
                // Retain genuine standalone minus signs outside words.
                bool stroke = false;
                for (int j = 0; j < lines.size(); ++j) {
                    if (decoded.at(j).symbols.size() < 2 || decoded.at(j).score < .48) continue;
                    const auto &word = lines.at(j).bounds;
                    if (word.contains(line.bounds.center()) && word.width() > line.bounds.width()*1.8) {
                        stroke = true;
                        break;
                    }
                }
                if (stroke) continue;
            }
            const auto start = layer.text.size();
            appendLine(layer, line, decoded.at(i), src.size());
            if (line.region >= 0 && layer.text.size() > start) {
                auto data = layer.blocks[line.region].toMap();
                if (!data.contains(QStringLiteral("start"))) data.insert(QStringLiteral("start"), int(start + (start ? 1 : 0)));
                data.insert(QStringLiteral("end"), int(layer.text.size()));
                layer.blocks[line.region] = data;
            }
        }
        if (extract && !blocks.isEmpty() && !stop.stop_requested()) structure.extract(src,blocks,layer,stop,candidates);
        if (degrees) for (auto &span : layer.spans) {
            span.box = projection.mapRect(span.box);
            if (degrees != 180) span.vertical = !span.vertical;
        }
        return layer;
    }
};

OcrEngine::OcrEngine(bool english, bool gpu, bool layout, bool orient, bool handwriting, bool quantized) try
{
    if (gpu && directMLAvailable()) {
        try { d = std::make_unique<Impl>(english, true, layout, orient, handwriting); }
        catch (const std::exception &) { /* Partial driver support. Use the CPU provider below. */ }
    }
    if (!d && quantized && !handwriting && int8Available()) {
        try { d = std::make_unique<Impl>(english, false, layout, orient, false, true); }
        catch (const std::exception &) { /* Fall back to original weights. */ }
    }
    if (!d) d = std::make_unique<Impl>(english, false, layout, orient, handwriting);
}
catch (const Ort::Exception &e) { throw BookLoadError(uiTr("无法加载 OCR 模型 · ") + QString::fromUtf8(e.what()).left(160)); }

bool OcrEngine::usingDirectML() const { return d && d->gpu; }
bool OcrEngine::usingInt8() const { return d && d->quantized; }
bool OcrEngine::int8Available()
{
    return QFileInfo(asset(QStringLiteral("int8/rec.onnx"))).isFile()
        && QFileInfo(asset(QStringLiteral("int8/en_rec.onnx"))).isFile();
}
bool OcrEngine::directMLAvailable()
{
    return QFileInfo::exists(asset(QStringLiteral("dml/onnxruntime.dll"))) &&
           QFileInfo::exists(asset(QStringLiteral("dml/DirectML.dll")));
}
QString OcrEngine::analyzeSelection(const QImage &image, const QString &mode, int detail, const std::stop_token &stop)
{
    if (mode == u"formula") return d->structure.formula(image, stop);
    const auto source = mode == u"unwarp" ? d->structure.unwarp(image) : image;
    WordLayer layer;
    try { layer = d->process(source, detail, stop, false); }
    catch (const Ort::Exception &) {
        if (!d->gpu && !d->quantized) throw;
        d = std::make_unique<Impl>(d->english, false, d->layout, d->orient, d->handwriting);
        layer = d->process(source, detail, stop, false);
    }
    if (mode == u"table" && !stop.stop_requested()) return d->structure.table(image, layer);
    return layer.text;
}
bool OcrEngine::available()
{
    if (!directMLAvailable() && !QFileInfo::exists(asset(QStringLiteral("onnxruntime.dll")))) return false;
    for (const auto &part : {QStringLiteral("det.onnx"),
                             QStringLiteral("rec.onnx"), QStringLiteral("en_rec.onnx"), QStringLiteral("ppocrv5_dict.txt")})
        if (!QFileInfo::exists(asset(part))) return false;
    return true;
}
bool OcrEngine::pipelineAvailable()
{
    if (QThread::idealThreadCount() < 8) return false;
#ifdef Q_OS_WIN
    MEMORYSTATUSEX status{sizeof(status)};
    if (!GlobalMemoryStatusEx(&status) || status.ullAvailPhys < (2ULL << 30)) return false;
#endif
    return true;
}
bool OcrEngine::hasPreparedPage() const { return d && d->prepared.has_value(); }
void OcrEngine::discardPreparedPage() { if (d) d->prepared.reset(); }

WordLayer OcrEngine::read(const QImage &image, int detail, const std::stop_token &stop, const QImage &next,
                          const std::stop_token &prefetch, bool extract, int candidates)
{
    try {
        if (d->gpu || d->quantized) {
            try {
                if (d->gpu) return d->process(image, detail, stop, true, {}, {}, extract, candidates);
                return d->process(image, detail, stop, true, next, prefetch, extract, candidates);
            }
            catch (const Ort::Exception &) {
                d = std::make_unique<Impl>(d->english, false, d->layout, d->orient, d->handwriting);
            }
        }
        return d->process(image, detail, stop, true, next, prefetch, extract, candidates);
    }
    catch (const Ort::Exception &e) { throw BookLoadError(uiTr("OCR 推理失败 · ") + QString::fromUtf8(e.what()).left(160)); }
}
#else
struct OcrEngine::Impl {};
OcrEngine::OcrEngine(bool, bool, bool, bool, bool, bool) {}
bool OcrEngine::usingInt8() const { return false; }
bool OcrEngine::int8Available() { return false; }
bool OcrEngine::directMLAvailable() { return false; }
bool OcrEngine::usingDirectML() const { return false; }
QString OcrEngine::analyzeSelection(const QImage &, const QString &, int, const std::stop_token &) { return {}; }
bool OcrEngine::available() { return false; }
WordLayer OcrEngine::read(const QImage &, int, const std::stop_token &, const QImage &, const std::stop_token &, bool, int) { throw BookLoadError(uiTr("未安装本地文字识别组件")); }
bool OcrEngine::pipelineAvailable() { return false; }
bool OcrEngine::hasPreparedPage() const { return false; }
void OcrEngine::discardPreparedPage() {}
#endif
OcrEngine::~OcrEngine() = default;
} // namespace mread

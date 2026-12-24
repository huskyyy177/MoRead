#include "OcrEngine.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QPainter>
#include <QRegularExpression>
#include <QTransform>
#include <QThread>
#include <QtMath>
#include <array>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>
#ifdef MOREAD_HAS_OCR
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#endif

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

#ifdef MOREAD_HAS_OCR
namespace {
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
Ort::Env &environment()
{
    static QLibrary library(asset(QStringLiteral("onnxruntime.dll")));
    static const bool ready = [] {
        library.setLoadHints(QLibrary::PreventUnloadHint);
        const auto api = reinterpret_cast<decltype(&OrtGetApiBase)>(library.resolve("OrtGetApiBase"));
        ensure(api && api()->GetApi(ORT_API_VERSION), QStringLiteral("无法初始化 ONNX Runtime，请检查 ocr 目录"));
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

struct Model {
    Ort::Session session{nullptr};
    std::string input, output;
    explicit Model(const QString &filename) {
        auto &env = environment();
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(qBound(1, QThread::idealThreadCount() / 3, 3));
        options.SetInterOpNumThreads(1);
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        options.AddConfigEntry("session.intra_op.allow_spinning", "0");
        options.DisableCpuMemArena();
        options.DisableMemPattern();
        const auto path = asset(filename).toStdWString();
        session = Ort::Session(env, path.c_str(), options);
        Ort::AllocatorWithDefaultOptions alloc;
        ensure(session.GetInputCount() == 1 && session.GetOutputCount() > 0, QStringLiteral("OCR 模型接口不匹配"));
        input = session.GetInputNameAllocated(0, alloc).get();
        output = session.GetOutputNameAllocated(0, alloc).get();
    }
    Ort::Value run(const QImage &src, int width, int height, int paddedWidth) {
        const auto img = src.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                            .convertToFormat(QImage::Format_RGB888);
        ensure(!img.isNull(), QStringLiteral("文字识别图像缩放失败"));
        const size_t area = size_t(paddedWidth) * height;
        std::vector<float> pixels(3 * area, 0);
        for (int y = 0; y < height; ++y) {
            const auto *row = img.constScanLine(y);
            for (int x = 0; x < width; ++x) {
                auto *dst = pixels.data() + size_t(y) * paddedWidth + x;
                for (int channel = 0; channel < 3; ++channel)
                    dst[channel * area] = row[x * 3 + 2 - channel] * (1.f / 127.5f) - 1;
            }
        }
        const std::array<int64_t, 4> shape{1, 3, height, paddedWidth};
        auto info = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        auto value = Ort::Value::CreateTensor<float>(info, pixels.data(), pixels.size(), shape.data(), shape.size());
        const char *in = input.c_str(), *out = output.c_str();
        auto result = session.Run(Ort::RunOptions{nullptr}, &in, &value, 1, &out, 1);
        ensure(result.at(0).IsTensor(), QStringLiteral("无效的 OCR 结果"));
        return std::move(result.front());
    }
};

struct Line {
    QRectF bounds;             // normalized on the original page
    QPolygonF polygon;         // in unscaled source pixels, ordered along text
    bool vertical = false;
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
        ensure(lines.size() <= 1500, QStringLiteral("页面中候选文字过多，请框选其中一部分"));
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
        start = end;
    }
}
} // namespace

struct OcrEngine::Impl {
    Model detector{QStringLiteral("det.onnx")};
    Model recognizer;
    QStringList alphabet;
    explicit Impl(bool english) : recognizer(english ? QStringLiteral("en_rec.onnx") : QStringLiteral("rec.onnx")) {
        if (english) {
            Ort::AllocatorWithDefaultOptions alloc;
            auto metadata = recognizer.session.GetModelMetadata();
            auto chars = metadata.LookupCustomMetadataMapAllocated("character", alloc);
            ensure(chars && chars.get()[0], QStringLiteral("英文模型缺少字符表"));
            alphabet = QString::fromUtf8(chars.get()).split(QLatin1Char('\n'));
            if (alphabet.last().isEmpty()) alphabet.removeLast();
            alphabet.prepend(QString());
            alphabet.append(QStringLiteral(" "));
            return;
        }
        QFile input(asset(QStringLiteral("ppocrv5_dict.txt")));
        ensure(input.open(QFile::ReadOnly), QStringLiteral("无法读取 OCR 字符表"));
        alphabet << QString();
        while (!input.atEnd()) {
            auto row = input.readLine();
            while (row.endsWith('\n') || row.endsWith('\r')) row.chop(1);
            alphabet.append(QString::fromUtf8(row));
        }
        alphabet << QStringLiteral(" ");
    }

    Prediction predict(const QImage &image) {
        const int w = image.width(), pad = qMax(320, ((w+31)/32)*32);
        auto tensor = recognizer.run(image, w, 48, pad);
        const auto shape = tensor.GetTensorTypeAndShapeInfo().GetShape();
        ensure(shape.size() == 3 && shape[0] == 1 && shape[1] > 0 && shape[1] <= 4096 && shape[2] == alphabet.size(),
               QStringLiteral("PP-OCRv5 识别模型与字符表不匹配"));
        const auto *scores = tensor.GetTensorData<float>();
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

    WordLayer process(const QImage &image, int detail, const std::stop_token &stop) {
        ensure(!image.isNull(), QStringLiteral("没有可识别的页面图像"));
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
        auto output = detector.run(src, w, h, w);
        const auto shape = output.GetTensorTypeAndShapeInfo().GetShape();
        ensure(shape.size() == 4 && shape[0] == 1 && shape[1] == 1 && shape[2] > 0 && shape[3] > 0
               && shape[2] <= 2048 && shape[3] <= 2048, QStringLiteral("PP-OCRv5 检测模型输出不匹配"));
        auto lines = regions(output.GetTensorData<float>(), int(shape[3]), int(shape[2]), src.size(), stop);
        if (lines.isEmpty() && image.width() >= image.height()*2 && image.height() <= 240 && image.height() >= 10) {
            Line one;
            one.length = image.width(); one.height = image.height();
            one.polygon = QPolygonF(QRectF(image.rect())).mid(0,4);
            lines.append(one);
        }
        WordLayer layer;
        for (const auto &line : std::as_const(lines)) {
            if (stop.stop_requested()) return {};
            const auto crop = straighten(line, src);
            if (crop.isNull()) continue;
            auto pred = predict(crop);
            if (pred.score < .63 && (line.vertical || detail == 2)) {
                auto alt = predict(crop.transformed(QTransform().rotate(180)));
                if (alt.score > pred.score + .08) { pred = alt; pred.reversed = true; }
            }
            appendLine(layer, line, pred, src.size());
        }
        return layer;
    }
};

OcrEngine::OcrEngine(bool english) try : d(std::make_unique<Impl>(english)) {}
catch (const Ort::Exception &e) { throw BookLoadError(QStringLiteral("无法加载 OCR 模型 · ") + QString::fromUtf8(e.what()).left(160)); }
bool OcrEngine::available()
{
    for (const auto &part : {QStringLiteral("onnxruntime.dll"), QStringLiteral("det.onnx"),
                             QStringLiteral("rec.onnx"), QStringLiteral("en_rec.onnx"), QStringLiteral("ppocrv5_dict.txt")})
        if (!QFileInfo::exists(asset(part))) return false;
    return true;
}
WordLayer OcrEngine::read(const QImage &image, int detail, const std::stop_token &stop)
{
    try { return d->process(image, detail, stop); }
    catch (const Ort::Exception &e) { throw BookLoadError(QStringLiteral("OCR 推理失败 · ") + QString::fromUtf8(e.what()).left(160)); }
}
#else
struct OcrEngine::Impl {};
OcrEngine::OcrEngine(bool) {}
bool OcrEngine::available() { return false; }
WordLayer OcrEngine::read(const QImage &, int, const std::stop_token &) { throw BookLoadError(QStringLiteral("未安装本地文字识别组件")); }
#endif
OcrEngine::~OcrEngine() = default;
} // namespace mread

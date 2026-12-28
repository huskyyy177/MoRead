#pragma once
#include "core/ReadPdfBackend.h"
#include "core/BookData.h"
#include "core/UiText.h"
#include <QDir>
#include <QFile>

namespace mread {

// Build incremental updates against the already-open, read-only mapping.
// A worker sees only the current document's notes and selected OCR coordinates.
// No library database, OCR source path or user output path enters the process.
class ReadReview {
    QString path,author;
    QList<AnnotationRecord> records;
    QMap<int,WordLayer> layers;
    int expectedNotes=0,expectedLayers=0;
    qint64 length=0;
    qsizetype received=0;
    void clear()
    {
        if (!path.isEmpty()) QFile::remove(path);
        path.clear();
        author.clear();
        records.clear();
        layers.clear();
        length=received=0;
    }
public:
    ~ReadReview() { clear(); }

    QVariantMap run(PdfWorkspace &pdf,const QVariantMap &q,qsizetype size,QByteArray *output)
    {
        using namespace Qt::StringLiterals;
        const auto cmd=q.value(u"cmd"_s).toString();
        const QVariantMap ok{{u"ok"_s,true}};
        if (cmd==u"reviewClose") { clear(); return ok; }
        if (!pdf.available()) return {};
        if (cmd==u"reviewBegin") {
            clear();
            expectedNotes=q.value(u"notes"_s,-1).toInt();
            expectedLayers=q.value(u"layers"_s,-1).toInt();
            if (expectedNotes<0 || expectedNotes>100000 || expectedLayers<0 || expectedLayers>100000) return {};
            author=q.value(u"author"_s).toString().simplified().left(80);
            if (author.isEmpty()) author=u"MoRead"_s;
            path=QDir(qEnvironmentVariable("MOREAD_CONTAINER_TEMP")).filePath(u"review.pdf"_s);
            return ok;
        }
        if (path.isEmpty() || (received+=size)>(128LL<<20)) return {};
        if (cmd==u"reviewData" && length>0) {
            const auto offset=q.value(u"offset"_s,-1).toLongLong();
            QFile file(path);
            if (offset<0 || offset>=length || file.size()!=length || !file.open(QIODevice::ReadOnly) || !file.seek(offset)) return {};
            *output=file.read(4<<20);
            return {{u"length"_s,length}};
        }
        if (length) return {};
        if (cmd==u"reviewNotes") {
            const auto rows=q.value(u"notes"_s).toList();
            if (records.size()+rows.size()>expectedNotes) return {};
            for (const auto &item:rows) records.append(AnnotationRecord::fromVariant(item.toMap()));
            return ok;
        }
        if (cmd==u"reviewLayer") {
            const int page=q.value(u"page"_s,-1).toInt();
            if (page<0 || page>=pdf.properties().value(u"pageCount"_s).toInt() ||
                layers.size()>=expectedLayers || layers.contains(page)) return {};
            WordLayer layer;
            layer.text=q.value(u"text"_s).toString();
            layer.rotation=q.value(u"rotation"_s).toInt();
            const auto spans=q.value(u"spans"_s).toList();
            int last=0;
            for (const auto &item:spans) {
                const auto v=item.toList();
                if (v.size()!=7) return {};
                const auto start=v.at(0).toInt(),end=v.at(1).toInt();
                const QRectF box(v.at(2).toDouble(),v.at(3).toDouble(),v.at(4).toDouble(),v.at(5).toDouble());
                if (start<last || start>=end || end>layer.text.size() || !box.isValid() || !QRectF(-.01,-.01,1.02,1.02).contains(box)) return {};
                layer.spans.append({start,end,box,v.at(6).toBool()});
                last=start;
            }
            if (layer.spans.isEmpty()) return {};
            layers.insert(page,std::move(layer));
            return ok;
        }
        if (cmd==u"reviewWrite" && records.size()==expectedNotes && layers.size()==expectedLayers) {
            QString error;
            const QSet<int> pages(layers.keyBegin(),layers.keyEnd());
            if (!pdf.writeCopy(path,records,&error,pages,{},&layers,author)) return {{u"error"_s,error.left(1024)}};
            length=QFileInfo(path).size();
            layers.clear();
            records.clear();
            return {{u"ok"_s,true},{u"length"_s,length}};
        }
        return {};
    }
};
} // namespace mread

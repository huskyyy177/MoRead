// Each opt-in compatibility sample is opened once in a separate host process.
// Never import to a library, run actions, copy text or expose document strings.
#include "core/BookLoader.h"
#include "core/PdfReadSession.h"
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cstdio>

using namespace mread;
using namespace Qt::StringLiterals;

namespace {
QJsonObject probe(const QString &path)
{
    const auto fmt=BookLoader::detectFormat(path);
    QJsonObject result{{u"format"_s,formatLabel(fmt).toUpper()},{u"state"_s,u"rejected"_s}};
    if (fmt==BookFormat::Unknown) return result;
    try {
        if (fmt==BookFormat::Pdf) {
            PdfReadSession pdf;
            const auto status=pdf.load(path,{},{},false);
            if (status==QPdfDocument::Error::IncorrectPassword) {
                result.insert(u"state"_s,u"locked"_s);
                result.insert(u"isolated"_s,pdf.isolated());
                return result;
            }
            if (status==QPdfDocument::Error::Unknown || status==QPdfDocument::Error::FileNotFound) {
                result.insert(u"state"_s,u"probe-error"_s);
                return result;
            }
            if (status!=QPdfDocument::Error::None || pdf.pageCount()<1) return result;
            result.insert(u"state"_s,u"invalid-preview"_s);
            const auto points=pdf.pagePointSize(0);
            if (!points.isValid() || points.isEmpty()) return result;
            const auto scaled=points.scaled(240,300,Qt::KeepAspectRatio).toSize().expandedTo({1,1});
            if (pdf.render(0,scaled).isNull()) return result;
            result.insert(u"layout"_s,u"fixed"_s);
            result.insert(u"units"_s,pdf.pageCount());
            result.insert(u"outline"_s,qint64(pdf.outline().size()));
            result.insert(u"isolated"_s,pdf.isolated());
        } else {
            const auto book=BookLoader::load(path);
            result.insert(u"isolated"_s,book.isolated);
            result.insert(u"layout"_s,book.fixedLayout?u"fixed"_s:u"flow"_s);
            const auto count=book.fixedLayout ? qMax(book.fixedPages.size(),book.comicPages.size())
                                              : book.chapters.size();
            result.insert(u"units"_s,qint64(count));
            result.insert(u"outline"_s,qint64(book.toc.size()));
            if (fmt==BookFormat::Html || fmt==BookFormat::Markdown || fmt==BookFormat::Epub)
                result.insert(u"missingAssets"_s,book.missingLocalAssets);
            if (count<1) { result.insert(u"state"_s,u"empty"_s); return result; }
            if (book.previewPage && book.previewPage(0,240).isNull()) {
                result.insert(u"state"_s,u"invalid-preview"_s);
                return result;
            }
            if (book.streamedHtml && book.streamedHtml(0).isEmpty()) {
                result.insert(u"state"_s,u"empty"_s);
                return result;
            }
        }
        result.insert(u"state"_s,u"open"_s);
    } catch (const BookLoadError &) {
        // A file may have deliberately invalid content. Do not echo its name.
    } catch (...) {
        result.insert(u"state"_s,u"unexpected-error"_s);
    }
    return result;
}
}

int main(int argc,char **argv)
{
    QGuiApplication app(argc,argv);
    QStandardPaths::setTestModeEnabled(true);
    const auto args=app.arguments();
    if (args.size()!=2) return 2;
    if (!QFileInfo(app.applicationDirPath()+u"/moread_reader_worker.exe"_s).isFile()) return 3;
    const QFileInfo source(args.at(1));
    if (!source.isFile() || source.isSymLink() || source.isRelative()) return 2;
    QTemporaryDir storage;
    if (!storage.isValid()) return 3;
    qputenv("MOREAD_DATA_DIR",storage.path().toUtf8());
    const auto data=QJsonDocument(probe(source.absoluteFilePath())).toJson(QJsonDocument::Compact);
    return fwrite(data.constData(),1,size_t(data.size()),stdout)==size_t(data.size()) ? 0 : 3;
}

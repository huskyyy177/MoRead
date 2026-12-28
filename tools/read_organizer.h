#pragma once
#include "core/PdfOrganizer.h"
#include "core/PdfSignature.h"
#include "core/PdfStudio.h"
#include "core/UiText.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <qt_windows.h>

namespace mread {
// All inputs have private, generated names. The worker knows neither the
// destination directory nor the original names of any of the documents.
class ReadOrganizer {
    QDir scratch{qEnvironmentVariable("MOREAD_CONTAINER_TEMP")};
    QStringList outputs;
    static void check(bool ok)
    {
        if (!ok) throw uiTr("隔离进程无法暂存 PDF，请检查文件和可用空间");
    }

public:
    using Fetch=std::function<bool(const QString &,const QString &,QFile &)>;
    QVariantMap open(const QVariantMap &query,QByteArrayView bytes,const Fetch &fetch,
                     const std::function<void(int)> &progress)
    {
        using namespace Qt::StringLiterals;
        if (!outputs.isEmpty()) return {};
        const bool signature = query.value(u"cmd"_s).toString() == u"inspectSignature";
        if (signature) check(bytes.size() <= (512LL << 20));
        const auto path=scratch.filePath(u"input.pdf"_s);
        {
            QFile file(path);
            check(file.open(QIODevice::WriteOnly|QIODevice::NewOnly));
            for (qsizetype n=0;n<bytes.size();) {
                const auto size=qMin<qsizetype>(4<<20,bytes.size()-n);
                check(file.write(bytes.data()+n,size)==size);
                n+=size;
            }
            check(file.flush());
        }
        if (signature) {
            const auto password = query.value(u"password"_s).toString();
            const int page = query.value(u"page"_s, -2).toInt();
            const int number = query.value(u"number"_s).toInt();
            check(page >= -1 && number > 0 && password.size() <= 1024);
            return PdfSignature::inspectStaged(path, password, page, number);
        }
        const auto copy=[&](const QString &kind,int index) {
            const auto name=scratch.filePath(u"other-%1.pdf"_s.arg(index));
            QFile file(name);
            check(file.open(QIODevice::WriteOnly|QIODevice::NewOnly) &&
                  fetch(kind,QString::number(index),file) && file.flush());
            return name;
        };
        if (query.value(u"cmd"_s).toString()==u"verifyCopy") {
            const auto edited=copy(u"edited"_s,1);
            const auto count=query.value(u"pages"_s).toInt();
            const auto password=query.value(u"password"_s).toString();
            const auto restore=query.value(u"restore"_s).toBool();
            check(count>0 && count<=1000000 && password.size()<=1024);
            const auto result=verifyPdfCopy(path,password,count,edited,restore);
            if (result!=edited) outputs.append(result);
            return {{u"verified"_s,true},{u"parts"_s,outputs.size()}};
        }
        PdfOrganizer::Request args;
        args.source=path;
        args.operation=query.value(u"operation"_s).toString();
        args.pages=query.value(u"pages"_s).toString();
        args.dpi=query.value(u"dpi"_s).toInt();
        args.turn=query.value(u"turn"_s).toInt();
        args.group=query.value(u"group"_s).toInt();
        const int files=query.value(u"files"_s).toInt();
        check(files>0 && files<=101 && (files==1 || args.operation==u"merge"));
        QStringList inputs{path};
        for (int i=1;i<files;++i) inputs.append(copy(u"merge"_s,i));
        const auto items=query.value(u"regions"_s).toList();
        check(items.size()<=1000);
        for (const auto &item:items) {
            const auto row=item.toList();
            check(row.size()==5);
            const QRectF box(row.at(1).toDouble(),row.at(2).toDouble(),row.at(3).toDouble(),row.at(4).toDouble());
            args.redactions.append(QVariantMap{{u"page"_s,row.at(0)},{u"rect"_s,box}});
        }
        const int count=PdfOrganizer::prepareParts(args,inputs,scratch,{},progress);
        for (int i=1;i<=count;++i) outputs.append(scratch.filePath(u"part-%1.pdf"_s.arg(i,4,10,QLatin1Char('0'))));
        return {{u"parts"_s,count}};
    }

    QVariantMap data(const QVariantMap &query,QByteArray *block) const
    {
        using namespace Qt::StringLiterals;
        const int part=query.value(u"part"_s).toInt();
        const qint64 offset=query.value(u"offset"_s,-1).toLongLong();
        if (query.value(u"cmd"_s).toString()!=u"jobData" || part<1 || part>outputs.size() || offset<0) return {};
        QFile file(outputs.at(part-1));
        if (!file.open(QIODevice::ReadOnly) || offset>=file.size() || !file.seek(offset)) return {};
        *block=file.read(4<<20);
        return {{u"length"_s,file.size()}};
    }
};
} // namespace mread

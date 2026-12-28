#include "ReadChannel.h"
#include "PdfSandbox.h"
#include "UiText.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QScopeGuard>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <atomic>

namespace mread {
using namespace Qt::StringLiterals;

struct ReadChannel::Io final : QObject {
    PdfSandbox box;
    QProcess worker{this};
    std::atomic_bool alive{false};
    int sequence=0;
    bool recipient=false;

    QVariantMap stop(const QString &error)
    {
        alive=false;
        if (error.isEmpty() && worker.state()==QProcess::Running) {
            worker.closeWriteChannel();
            worker.waitForFinished(300);
        }
        if (worker.state()!=QProcess::NotRunning) box.terminate();
        if (worker.state()!=QProcess::NotRunning) worker.waitForFinished(600);
        return {{u"error"_s,error.isEmpty() || worker.state()!=QProcess::NotRunning || !worker.exitCode()
            ? error : error+u" (%1)"_s.arg(static_cast<quint32>(worker.exitCode()),0,16)}};
    }

    QVariantMap exchange(QVariantMap request,QByteArray *plane,const Companion &grant={},
                         const std::stop_token &cancel={},const Progress &progress={})
    {
        const auto failure=uiTr("隔离读取进程没有响应，请重新打开文档");
        if (!alive || worker.state()!=QProcess::Running) return stop(failure);
        QElapsedTimer deadline;
        deadline.start();
        const auto command=request.value(u"cmd"_s).toString();
        if (recipient && sequence && command!=u"size" && command!=u"render") return {};
        const bool generating=!sequence && (command==u"organize" || command==u"verifyCopy");
        const int timeout=generating ? 600000 : sequence==0 || command==u"reviewWrite" ? 90000:20000;
        request.insert(u"seq"_s,sequence+1);
        const auto message=QJsonDocument::fromVariant(request).toJson(QJsonDocument::Compact)+'\n';
        if (message.size()>maxRequest) return {{u"error"_s,uiTr("文档内容超出隔离读取上限")}};
        if (!box.readerDeadline(timeout/1000+2)) return stop(failure);
        const auto disarm=qScopeGuard([&] { box.readerDeadline(0); });
        ++sequence;
        if (worker.write(message)!=message.size()) return stop(failure);
        while (worker.bytesToWrite()>0)
            if (!worker.waitForBytesWritten(2000) || deadline.elapsed()>timeout) return stop(failure);
        QByteArray header;
        qint64 stderrSize=0;
        const auto wait=[&] {
            if (!worker.bytesAvailable()) worker.waitForReadyRead(80);
            stderrSize+=worker.readAllStandardError().size();
            return !cancel.stop_requested() && deadline.elapsed()<timeout && stderrSize<=262144 && worker.state()==QProcess::Running;
        };
        QJsonObject reply;
        int lastProgress=-1;
        for (int part=0;;++part) {
            header.clear();
            while (!header.endsWith('\n')) {
                if (!wait()) return stop(failure);
                if (worker.bytesAvailable()) header+=worker.readLine(65536);
                if (header.size()>maxReply) return stop(failure);
            }
            const auto doc=QJsonDocument::fromJson(header);
            if (!doc.isObject()) return stop(failure);
            reply=doc.object();
            if (reply.take(u"seq"_s).toInt(-1)!=sequence) return stop(failure);
            if (reply.contains(u"jobProgress"_s)) {
                const int current=reply.value(u"jobProgress"_s).toInt(-1);
                if (!generating || current<=lastProgress || current>90 || reply.size()!=2 ||
                    reply.value(u"bytes"_s).toInt(-1)!=0) return stop(failure);
                lastProgress=current;
                if (progress) progress(current);
                continue;
            }
            if (!reply.contains(u"companion"_s)) break;
            if (sequence!=1 || !grant || part>=8192 || header.size()>16384 ||
                reply.value(u"bytes"_s).toInt(-1)!=0 || worker.bytesAvailable()) return stop(failure);
            const auto path=grant(reply.value(u"companion"_s).toString(),reply.value(u"name"_s).toString());
            const auto length=path.isEmpty()?0:QFileInfo(path).size();
            const auto handle=length>0?box.grantRead(path,length):0;
            const QJsonObject response{{u"handle"_s,handle},{u"length"_s,handle>0?length:0}};
            const auto answer=QJsonDocument(response).toJson(QJsonDocument::Compact)+'\n';
            if (worker.write(answer)!=answer.size()) return stop(failure);
            while (worker.bytesToWrite()>0)
                if (!worker.waitForBytesWritten(2000) || deadline.elapsed()>timeout) return stop(failure);
        }
        const auto size=reply.take(u"bytes"_s).toInt(-1);
        if (size<0 || size>maxPlane || (size && !plane)) return stop(failure);
        if (plane) {
            plane->resize(size);
            qsizetype offset=0;
            while (offset<size) {
                if (!wait()) return stop(failure);
                const auto n=worker.read(plane->data()+offset,size-offset);
                if (n<0) return stop(failure);
                offset+=n;
            }
        }
        if (worker.bytesAvailable()) return stop(failure);
        return reply.toVariantMap();
    }

    QVariantMap begin(const QString &path,QVariantMap request,const Companion &grant,
                      const std::stop_token &cancel,const Progress &progress)
    {
        const QFileInfo file(path);
        if (sequence || !file.isFile() || !file.isAbsolute() || file.size()<=0 || file.size()>(2LL<<30))
            return stop(uiTr("无法向沙箱提供只读文档"));
        QString error;
        if (!box.start(worker,&error,PdfSandbox::Reader)) return stop(error);
        const qint64 handle=box.grantRead(path,file.size());
        if (handle<=0) return stop(uiTr("无法向沙箱提供只读文档"));
        request.insert(u"handle"_s,handle);
        request.insert(u"length"_s,file.size());
        alive=true;
        return exchange(request,nullptr,grant,cancel,progress);
    }

    QVariantMap beginRecipient(const QString &path,const QString &identity,const QString &password,
                               const std::stop_token &cancel)
    {
        const QFileInfo source(path), key(identity);
        const bool probe=identity.isEmpty();
        const auto valid=[](const QFileInfo &file,qint64 max) {
            return file.isAbsolute() && !file.filePath().startsWith(u"//") && !file.isSymLink() &&
                   file.isFile() && file.size()>0 && file.size()<=max;
        };
        if (sequence || cancel.stop_requested() || !valid(source,512LL<<20) || password.size()>1024 ||
            password.contains(QChar::Null) || (probe && !password.isEmpty())) return {};
        if (!probe && (!valid(key,16LL<<20) || key==source ||
              (key.suffix().toLower()!=u"p12" && key.suffix().toLower()!=u"pfx")))
            return stop(uiTr("请选择收件人的 PFX 或 P12 证书"));
        QString error;
        if (!box.start(worker,&error,PdfSandbox::Recipient)) return stop(error);
        const auto handle=box.grantRead(path,source.size());
        if (handle<=0 || cancel.stop_requested()) return stop(uiTr("无法向沙箱提供只读文档"));
        QVariantMap request{{u"cmd"_s,probe ? u"recipientProbe"_s : u"recipientOpen"_s},
                            {u"handle"_s,handle},{u"length"_s,source.size()}};
        if (!probe) {
            const auto cert=box.grantRead(identity,key.size());
            if (cert<=0) return stop(uiTr("请选择收件人的 PFX 或 P12 证书"));
            request.insert(u"identity"_s,cert);
            request.insert(u"identityLength"_s,key.size());
            request.insert(u"password"_s,password);
        }
        recipient=true;
        alive=true;
        const auto report=exchange(std::move(request),nullptr,{},cancel);
        // Accept only the specific fields of a reader handshake. Do not trust
        // arbitrary document properties or display worker-provided diagnostics.
        if (report.value(u"recipient"_s).metaType().id()!=QMetaType::Bool ||
            !report.value(u"recipient"_s).toBool() || report.contains(u"denied"_s) || cancel.stop_requested()) return {};
        if (probe) return {{u"recipient"_s,true}};
        const int count=report.value(u"count"_s).toInt();
        if (count<1 || count>100000) return {};
        return {{u"recipient"_s,true},{u"count"_s,count}};
    }
};

struct ReadChannel::State {
    QThread thread;
    Io *io = new Io;
    State()
    {
        io->moveToThread(&thread);
        QObject::connect(&thread,&QThread::finished,io,&QObject::deleteLater);
        QObject::connect(&io->worker,&QProcess::finished,io,[p=io] { p->alive=false; });
        thread.start();
    }
    ~State()
    {
        QMetaObject::invokeMethod(io,[this] { io->stop({}); },Qt::BlockingQueuedConnection);
        thread.quit();
        thread.wait();
    }
};

ReadChannel::ReadChannel():d(std::make_unique<State>()) {}
ReadChannel::~ReadChannel()=default;

QVariantMap ReadChannel::startRecipient(const QString &source,const QString &identity,const QString &password,
                                        const std::stop_token &cancel)
{
    QVariantMap reply;
    QMetaObject::invokeMethod(d->io,[&] { reply=d->io->beginRecipient(source,identity,password,cancel); },
                              Qt::BlockingQueuedConnection);
    return reply;
}

QVariantMap ReadChannel::start(const QString &source,QVariantMap request,const Companion &grant,
                               const std::stop_token &cancel,const Progress &progress)
{
    QVariantMap reply;
    request.insert(u"english"_s,uiTr("取消")==u"Cancel");
    QMetaObject::invokeMethod(d->io,[&] { reply=d->io->begin(source,std::move(request),grant,cancel,progress); },Qt::BlockingQueuedConnection);
    if (cancel.stop_requested()) return {{u"error"_s,uiTr("已取消，未保存副本")}};
    return reply;
}

void ReadChannel::receivePdf(int index,const QString &staging,qint64 &remaining,const std::stop_token &cancel) const
{
    QFile output(staging);
    if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) throw uiTr("无法创建 PDF 暂存文件");
    qint64 length=0,offset=0;
    do {
        if (cancel.stop_requested()) throw uiTr("已取消，未保存副本");
        QByteArray block;
        const auto reply=call({{u"cmd"_s,u"jobData"_s},{u"part"_s,index},{u"offset"_s,offset}},&block);
        if (!offset) length=reply.value(u"length"_s).toLongLong();
        if (length<=0 || length>remaining || reply.value(u"length"_s).toLongLong()!=length ||
            block.size()!=qMin<qint64>(length-offset,4<<20) || output.write(block)!=block.size())
            throw uiTr("副本超限、数据无效或磁盘空间不足，未保存");
        offset+=block.size();
    } while (offset<length);
    if (!output.flush()) throw uiTr("写入失败，请检查磁盘空间");
    remaining-=length;
}

QVariantMap ReadChannel::call(const QVariantMap &request,QByteArray *payload) const
{
    QVariantMap reply;
    if (!healthy()) return {{u"error"_s,uiTr("隔离读取进程已退出，请重新打开文档")}};
    QMetaObject::invokeMethod(d->io,[&] { reply=d->io->exchange(request,payload); },Qt::BlockingQueuedConnection);
    return reply;
}

bool ReadChannel::healthy() const { return d && d->io->alive; }

QImage ReadChannel::pixels(const QVariantMap &reply,const QByteArray &bytes,QSize expected)
{
    const int w=reply.value(u"w"_s).toInt(),h=reply.value(u"h"_s).toInt();
    if (w<=0 || h<=0 || w>32768 || h>32768 || qint64(w)*h*4!=bytes.size() || bytes.size()>maxPlane ||
        (!expected.isEmpty() && expected!=QSize(w,h))) return {};
    return QImage(reinterpret_cast<const uchar*>(bytes.constData()),w,h,w*4,QImage::Format_ARGB32_Premultiplied).copy();
}

QImage ReadChannel::image(const QVariantMap &request,QSize expected) const
{
    QByteArray bytes;
    const auto reply=call(request,&bytes);
    return pixels(reply,bytes,expected);
}

} // namespace mread

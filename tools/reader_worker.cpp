// One document per process. Related assets are requested by logical name only
// during the opening handshake. The broker controls all host file access.
#include "read_book.h"
#include "read_review.h"
#include "read_organizer.h"
#include <QBuffer>
#include "core/ReadChannel.h"
#include "core/ReadPdfBackend.h"
#include "core/UiText.h"
#include <qt_windows.h>
#include <QFile>
#include <QDir>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <fcntl.h>
#include <io.h>
#include <cstdio>

using namespace Qt::StringLiterals;
using namespace mread;
namespace {
bool send(QVariantMap reply,int seq,QImage image,const QByteArray &block={})
{
    if (!image.isNull()) image=image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const auto size=image.isNull()?block.size():image.sizeInBytes();
    if (size>ReadChannel::maxPlane) return false;
    reply.insert(u"seq"_s,seq);
    reply.insert(u"bytes"_s,size);
    const auto json=QJsonDocument::fromVariant(reply).toJson(QJsonDocument::Compact)+'\n';
    if (json.size()>ReadChannel::maxReply || std::fwrite(json.data(),1,json.size(),stdout)!=size_t(json.size())) return false;
    const void *data=image.isNull()?static_cast<const void*>(block.constData()):image.constBits();
    if (size && std::fwrite(data,1,size,stdout)!=size_t(size)) return false;
    return std::fflush(stdout)==0;
}
}

int main(int argc,char **argv)
{
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
    const auto scratch=qEnvironmentVariable("MOREAD_CONTAINER_TEMP");
    if (scratch.isEmpty() || !QDir::isAbsolutePath(scratch)) return 10;
    const auto path=scratch.toStdWString();
    if (!SetEnvironmentVariableW(L"TEMP",path.c_str()) || !SetEnvironmentVariableW(L"TMP",path.c_str())) return 11;
    QGuiApplication application(argc,argv);
    if (!QDir().mkpath(scratch)) return 12;
    QCoreApplication::setLibraryPaths({QCoreApplication::applicationDirPath()});
    QImageReader::setAllocationLimit(160);
    QFile input;
    if (!input.open(stdin,QIODevice::ReadOnly|QIODevice::Unbuffered)) return 1;
    HANDLE source=nullptr, mapping=nullptr;
    const void *mapped=nullptr;
    const auto release=qScopeGuard([&] {
        if (mapped) UnmapViewOfFile(mapped);
        if (mapping) CloseHandle(mapping);
        if (source) CloseHandle(source);
    });
    ReadPdfBackend pdf;
    ReadReview review;
    QImage cover;
    bool assetOnly=false;
    std::unique_ptr<ReadOrganizer> job;
    std::unique_ptr<ReadBookBackend> book;
    const auto receiveFile=[&input](const QString &kind,const QString &name,QIODevice &destination,qint64 limit)->bool {
        if (!send({{u"companion"_s,kind},{u"name"_s,name}},1,{})) return {};
        const auto reply=QJsonDocument::fromJson(input.readLine(512)).object();
        const auto h=reinterpret_cast<HANDLE>(reply.value(u"handle"_s).toInteger());
        if (!h) return {};
        const auto close=qScopeGuard([&] { CloseHandle(h); });
        const auto length=reply.value(u"length"_s).toInteger();
        LARGE_INTEGER fileSize{};
        if (length<=0 || length>limit || !GetFileSizeEx(h,&fileSize) || fileSize.QuadPart!=length) return false;
        QByteArray buffer(qMin<qint64>(length,4<<20),Qt::Uninitialized);
        for (qint64 offset=0;offset<length;) {
            DWORD n=0;
            if (!ReadFile(h,buffer.data(),DWORD(qMin<qint64>(buffer.size(),length-offset)),&n,nullptr) ||
                n==0 || destination.write(buffer.constData(),n)!=n) return false;
            offset+=n;
        }
        return true;
    };
    const auto companion=[&](const QString &kind,const QString &name)->QByteArray {
        QBuffer data;
        if (!data.open(QIODevice::WriteOnly) || !receiveFile(kind,name,data,512LL<<20)) return {};
        return data.data();
    };
    int seq=0;
    for (;;) {
        const auto line=input.readLine(ReadChannel::maxRequest+2);
        if (line.isEmpty()) return 0;
        if (!line.endsWith('\n') || line.size()>ReadChannel::maxRequest) return 2;
        const auto query=QJsonDocument::fromJson(line).object().toVariantMap();
        if (query.value(u"seq"_s,-1).toInt()!=++seq) return 3;
        QVariantMap result;
        QImage image;
        QByteArray payload;
        try {
            if (seq==1) {
                if (query.value(u"english"_s).toBool()) applyUiLanguage(u"en"_s);
                const auto length=query.value(u"length"_s).toLongLong();
                const auto handle=query.value(u"handle"_s).toLongLong();
                if (length<=0 || length>(2LL<<30) || handle<=0) return 4;
                source=reinterpret_cast<HANDLE>(handle);
                LARGE_INTEGER sourceSize{};
                if (!GetFileSizeEx(source,&sourceSize) || sourceSize.QuadPart!=length) return 5;
                mapping=CreateFileMappingW(source,nullptr,PAGE_READONLY,0,0,nullptr);
                if (mapping) mapped=MapViewOfFile(mapping,FILE_MAP_READ,0,0,SIZE_T(length));
                if (!mapped) return 6;
                const auto bytes=QByteArrayView(static_cast<const char*>(mapped),length);
                const auto operation=query.value(u"cmd"_s).toString();
                if (operation==u"pdf") result=pdf.open(query,bytes);
                else if (operation==u"decodeCover") {
                    assetOnly=true;
                    cover=ReadBookBackend::coverPixels(bytes,query.value(u"edge"_s).toInt());
                    result={{u"w"_s,cover.width()},{u"h"_s,cover.height()}};
                }
                else if (operation==u"bundleCount") {
                    assetOnly=true;
                    ZipArchive archive;
                    const auto raw=QByteArray::fromRawData(bytes.data(),bytes.size());
                    if (archive.openFromData(raw) && !archive.hasNonCanonicalNames())
                        result={{u"entries"_s,archive.names().size()}};
                }
                else if (operation==u"organize" || operation==u"verifyCopy" || operation==u"inspectSignature") {
                    job=std::make_unique<ReadOrganizer>();
                    result=job->open(query,bytes,[&](const QString &kind,const QString &index,QFile &file) {
                        return receiveFile(kind,index,file,2LL<<30);
                    },[&](int n) {
                        if (!send({{u"jobProgress"_s,n}},seq,{})) throw uiTr("已取消，未保存副本");
                    });
                }
                else if (operation==u"book") {
                    book=std::make_unique<ReadBookBackend>();
                    result=book->open(query,bytes,companion);
                } else return 6;
            } else {
                if (query.contains(u"handle"_s)) return 7;
                if (assetOnly) {
                    if (seq!=2 || query.value(u"cmd"_s).toString()!=u"coverPixels" || cover.isNull()) return 7;
                    image=std::move(cover);
                    result={{u"w"_s,image.width()},{u"h"_s,image.height()}};
                }
                else if (job) result=job->data(query,&payload);
                else if (book) result=book->run(query,&image,&payload);
                else if (query.value(u"cmd"_s).toString().startsWith(u"review"))
                    result=review.run(pdf.reviewWorkspace(),query,line.size(),&payload);
                else result=pdf.run(query,&image);
            }
        } catch (const QString &why) {
            result={{u"error"_s,why.left(1024)}};
        } catch (const BookLoadError &why) {
            result={{u"error"_s,why.message().left(1024)}};
        } catch (...) {
            result={{u"error"_s,uiTr("文档读取失败")}};
        }
        if (payload.size()>ReadChannel::maxPlane ||
            (payload.isEmpty() && QJsonDocument::fromVariant(result).toJson(QJsonDocument::Compact).size()>ReadChannel::maxReply-128)) {
            result={{u"error"_s,uiTr("文档内容超出隔离读取上限")}};
            payload.clear();
            image={};
        }
        if (!send(result,seq,std::move(image),payload)) return 9;
    }
}

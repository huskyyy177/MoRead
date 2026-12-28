#include "core/UiText.h"
#include "ComicDecoder.h"
#include "../core/BookData.h"
#include <QCoreApplication>
#include <QFile>
#include <QLibrary>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QVector>

#include <Common/MyInitGuid.h>
#include <Common/MyCom.h>
#include <7zip/Archive/IArchive.h>
#include <7zip/IPassword.h>

namespace mread {
namespace {
constexpr qint64 pageLimit = 128LL << 20;
constexpr qint64 bookLimit = 3LL << 30;
using Sink = std::function<bool(const QString &, const QByteArray &)>;
using CreateObject = HRESULT (WINAPI *)(const GUID *, const GUID *, void **);

class Input final : public IInStream, public CMyUnknownImp {
public:
    Z7_COM_UNKNOWN_IMP_2(IInStream, ISequentialInStream)
public:
    QFile source;

    Z7_COM7F_IMF(Read(void *data, UInt32 size, UInt32 *processed)) override {
        const auto n = source.read(static_cast<char *>(data), size);
        if (processed) *processed = n >= 0 ? UInt32(n) : 0;
        return n < 0 ? E_FAIL : S_OK;
    }
    Z7_COM7F_IMF(Seek(Int64 offset, UInt32 origin, UInt64 *position)) override {
        if (origin > 2) return E_INVALIDARG;
        const auto base = origin == 0 ? 0LL : origin == 1 ? source.pos() : source.size();
        if (offset < -base || offset > source.size() - base || !source.seek(base + offset)) return E_INVALIDARG;
        if (position) *position = UInt64(source.pos());
        return S_OK;
    }
};

// GetStream and SetOperationResult delimit one image. Solid archives are
// passed to the library once, with the desired indices in archive order.
class Extract final : public IArchiveOpenCallback, public IArchiveExtractCallback,
                      public ICryptoGetTextPassword, public ISequentialOutStream, public CMyUnknownImp {
public:
    Z7_COM_UNKNOWN_IMP_5(IArchiveOpenCallback, IArchiveExtractCallback, IProgress,
                         ICryptoGetTextPassword, ISequentialOutStream)
public:
    const QString &password;
    const Sink &sink;
    QVector<QString> names;
    QString current;
    QByteArray data;
    qint64 total = 0;
    bool prompted = false, invalid = false, storageError = false, unsupported = false;

    Extract(const QString &key, const Sink &receiver) : password(key), sink(receiver) {}
    Z7_COM7F_IMF(SetTotal(const UInt64 *, const UInt64 *)) override { return S_OK; }
    Z7_COM7F_IMF(SetCompleted(const UInt64 *, const UInt64 *)) override { return S_OK; }
    Z7_COM7F_IMF(SetTotal(UInt64 size)) override { return size <= bookLimit ? S_OK : E_ABORT; }
    Z7_COM7F_IMF(SetCompleted(const UInt64 *)) override { return S_OK; }
    Z7_COM7F_IMF(CryptoGetTextPassword(BSTR *out)) override {
        prompted = true;
        if (password.isEmpty()) return E_ABORT;
        *out = SysAllocStringLen(reinterpret_cast<const wchar_t *>(password.utf16()), UINT(password.size()));
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    Z7_COM7F_IMF(GetStream(UInt32 index, ISequentialOutStream **out, Int32 mode)) override {
        *out = nullptr;
        current.clear();
        data.clear();
        if (index >= names.size()) return E_INVALIDARG;
        if (mode != NArchive::NExtract::NAskMode::kExtract || names.at(index).isEmpty()) return S_OK;
        current = names.at(index);
        *out = this;
        AddRef();
        return S_OK;
    }
    Z7_COM7F_IMF(PrepareOperation(Int32)) override { return S_OK; }
    Z7_COM7F_IMF(Write(const void *bytes, UInt32 size, UInt32 *processed)) override {
        if (processed) *processed = 0;
        if (data.size() + size > pageLimit || total + size > bookLimit) return E_ABORT;
        try { data.append(static_cast<const char *>(bytes), size); }
        catch (...) { return E_OUTOFMEMORY; }
        if (processed) *processed = size;
        total += size;
        return S_OK;
    }
    Z7_COM7F_IMF(SetOperationResult(Int32 result)) override {
        using namespace NArchive::NExtract::NOperationResult;
        if (result == kWrongPassword) invalid = true;
        if (result == kUnsupportedMethod) unsupported = true;
        if (current.isEmpty()) return S_OK;
        if (result != kOK) data.clear();
        try { storageError = !sink(current, data); } catch (...) { storageError = true; }
        current.clear();
        data.clear();
        return storageError ? E_ABORT : S_OK;
    }
};
}

ComicAccess decodeComic(const QString &path, const QString &password, const std::function<bool(const QString &)> &accept,
                        const std::function<bool(const QString &, const QByteArray &)> &receive,QVariantMap *inventory)
{
    using namespace Qt::StringLiterals;
    QLibrary library(QCoreApplication::applicationDirPath() + QStringLiteral("/moread_comics.dll"));
    auto factory = reinterpret_cast<CreateObject>(library.resolve("CreateObject"));
    if (!factory) return ComicAccess::Unavailable;
    auto *source = new Input;
    CMyComPtr<IInStream> input(source);
    source->source.setFileName(path);
    if (!source->source.open(QIODevice::ReadOnly)) throw BookLoadError(uiTr("无法打开漫画文件"));
    const auto header = source->source.peek(8);
    unsigned char id;
    if (header.startsWith("Rar!\x1a\x07\x01")) id = 0xcc;
    else if (header.startsWith("Rar!\x1a\x07")) id = 3;
    else if (header.startsWith("7z\xbc\xaf\x27\x1c")) id = 7;
    else if (header.startsWith("PK\x03\x04")) id = 1;
    else return ComicAccess::Unavailable;
    if (inventory) inventory->insert(u"container"_s,id==0xcc?u"RAR5"_s:id==3?u"RAR"_s:id==7?u"7z"_s:u"ZIP"_s);
    const GUID format{0x23170f69, 0x40c1, 0x278a, {0x10, 0, 0, 1, 0x10, id, 0, 0}};
    auto *extract = new Extract(password, receive);
    CMyComPtr<IArchiveOpenCallback> callback(extract);
    CMyComPtr<IInArchive> archive;
    if (factory(&format, &IID_IInArchive, reinterpret_cast<void **>(&archive)) != S_OK || !archive)
        return ComicAccess::Unavailable;
    if (archive->Open(input, nullptr, callback) != S_OK) {
        if (inventory && extract->prompted) inventory->insert(u"lockedDirectory"_s,true);
        if (extract->prompted && password.isEmpty()) return ComicAccess::NeedsPassword;
        if (extract->prompted) throw BookLoadError(uiTr("密码不正确，或漫画目录损坏"));
        throw BookLoadError(uiTr("漫画目录损坏或不支持此分卷格式"));
    }
    const auto close = qScopeGuard([&] { archive->Close(); });
    UInt32 count = 0;
    if (archive->GetNumberOfItems(&count) != S_OK || count > 100000) throw BookLoadError(uiTr("压缩包目录过大或无法读取"));
    extract->names.resize(count);
    if (inventory) {
        inventory->insert(u"entries"_s,count);
        inventory->insert(u"lockedDirectory"_s,extract->prompted);
    }
    int encrypted=0;
    QStringList algorithms;
    QVector<UInt32> entries;
    for (UInt32 i = 0; i < count; ++i) {
        auto flag = [&](PROPID property) {
            PROPVARIANT value{};
            const bool state = archive->GetProperty(i, property, &value) == S_OK && value.vt == VT_BOOL && value.boolVal;
            PropVariantClear(&value);
            return state;
        };
        if (flag(kpidIsDir)) continue;
        PROPVARIANT name{};
        const auto drop = qScopeGuard([&] { PropVariantClear(&name); });
        if (archive->GetProperty(i, kpidPath, &name) != S_OK || name.vt != VT_BSTR || !name.bstrVal
            || SysStringLen(name.bstrVal) > 4096) continue;
        auto key = QString::fromWCharArray(name.bstrVal).replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (!accept(key)) continue;
        if (flag(kpidEncrypted)) {
            if (!inventory && password.isEmpty()) return ComicAccess::NeedsPassword;
            ++encrypted;
            if (inventory && algorithms.size()<5) {
                PROPVARIANT method{};
                if (archive->GetProperty(i,kpidMethod,&method)==S_OK && method.vt==VT_BSTR && method.bstrVal) {
                    const auto value=QString::fromWCharArray(method.bstrVal, qMin<UINT>(256,SysStringLen(method.bstrVal)));
                    static const QRegularExpression cipher(u"(?:AES[- ]?(?:128|192|256)|7zAES|ZipCrypto)"_s,
                                                           QRegularExpression::CaseInsensitiveOption);
                    const auto match=cipher.match(value);
                    if (match.hasMatch() && !algorithms.contains(match.captured())) algorithms.append(match.captured());
                }
                PropVariantClear(&method);
            }
        }
        extract->names[i] = key;
        entries.append(i);
        if (entries.size() > 50000) throw BookLoadError(uiTr("漫画页数超过 50,000 页"));
    }
    if (inventory) {
        inventory->insert(u"lockedItems"_s,encrypted);
        if (!algorithms.isEmpty()) inventory->insert(u"algorithm"_s,algorithms.join(u" / "_s));
    }
    if (encrypted && password.isEmpty()) return ComicAccess::NeedsPassword;
    if (entries.isEmpty()) throw BookLoadError(uiTr("压缩包内没有支持的漫画图片"));
    const auto status = archive->Extract(entries.constData(), UInt32(entries.size()), 0, extract);
    if (extract->prompted && password.isEmpty()) return ComicAccess::NeedsPassword;
    if (extract->invalid || (extract->prompted && status != S_OK && !extract->storageError))
        throw BookLoadError(uiTr("密码不正确，或加密漫画损坏"));
    if (extract->storageError) throw BookLoadError(uiTr("漫画缓存空间不足或超出大小上限"));
    if (status != S_OK) throw BookLoadError(uiTr("无法读取该压缩方式，或漫画分卷不完整"));
    return ComicAccess::Open;
}
} // namespace mread

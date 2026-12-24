// libFuzzer harness for the ZIP/EPUB container reader.
// Build with: cmake -DMOREAD_BUILD_FUZZERS=ON (Clang) and run e.g.
//   moread_fuzz_zip -max_len=65536 corpus/
#include "core/Locator.h"
#include "core/ZipArchive.h"

#include <QByteArray>
#include <QString>

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    QByteArray bytes(reinterpret_cast<const char *>(data), static_cast<int>(size));
    mread::ZipArchive zip;
    QString error;
    if (!zip.openFromData(bytes, &error))
        return 0;
    const QStringList names = zip.names();
    for (const QString &name : names) {
        const QByteArray entry = zip.read(name);
        // Touch the decoded payload so decompression bugs surface in ASan.
        volatile int byteSum = 0;
        for (int i = 0; i < entry.size() && i < 4096; ++i)
            byteSum += static_cast<unsigned char>(entry.at(i));
        // Exercise the simplified CFI parser with arbitrary strings as well.
        int chapter = -1;
        qint64 offset = -1;
        mread::Locator::parseCfi(name, &chapter, &offset);
    }
    return 0;
}
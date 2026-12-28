#pragma once
#include <QByteArray>
#include <algorithm>

namespace mread::pades {

// DER encoding for the two outbound structures only. CMS construction,
// private key operations and certificate validation stay with the providers.
inline QByteArray der(unsigned char tag, const QByteArray &payload)
{
    QByteArray result(1, char(tag));
    auto n = payload.size();
    if (n < 128) {
        result.append(char(n));
    } else {
        QByteArray size;
        for (; n; n >>= 8) size.prepend(char(n & 255));
        result.append(char(0x80 | size.size())).append(size);
    }
    return result + payload;
}

inline QByteArray algorithm()
{
    // AlgorithmIdentifier for the 384-bit imprint (NIST 2.16.840.1.101.3.4.2.2).
    return QByteArray::fromHex("300b0609608648016503040202");
}

inline QByteArray request(const QByteArray &fields)
{
    // The sandbox can supply only an imprint and a positive, fixed-width
    // nonce. The host fixes the entire envelope, including certReq.
    if (fields.size() != 64 || !uchar(fields[48]) || uchar(fields[48]) >= 128) return {};
    return der(0x30, QByteArray::fromHex("020101") + der(0x30, algorithm() + der(4, fields.left(48)))
               + der(2, fields.mid(48)) + QByteArray::fromHex("0101ff"));
}

inline QByteArray certReference(const QByteArray &identifier, const QByteArray &issuer, QByteArray serial)
{
    if (identifier.size() != 48 || issuer.isEmpty() || uchar(issuer[0]) != 0x30 || issuer.size() > 32768
        || serial.isEmpty() || serial.size() > 64) return {};
    // Windows serial numbers are little endian. DER integers are signed.
    while (serial.size() > 1 && !serial.back()) serial.chop(1);
    std::reverse(serial.begin(), serial.end());
    if (uchar(serial[0]) >= 128) serial.prepend(char(0));
    const auto issuerSerial = der(0x30, der(0x30, der(0xa4, issuer)) + der(2, serial));
    const auto essCertId = der(0x30, algorithm() + der(4, identifier) + issuerSerial);
    return der(0x30, der(0x30, essCertId));
}
} // namespace mread::pades

// Private to PdfSignature.cpp. Windows owns the trust anchors. All evidence
// stores are transient and none of their certificates are installed.
constexpr char signatureStampOid[] = "1.2.840.113549.1.9.16.2.14";
constexpr DWORD offlineFlags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL | CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE
    | CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | CERT_CHAIN_REVOCATION_CHECK_CACHE_ONLY;

QByteArray signingCertificateV2(PCCERT_CONTEXT cert)
{
    // Generate the RFC 5035 ESSCertIDv2 for a new signature only.
    QByteArray id(48, Qt::Uninitialized);
    DWORD size = DWORD(id.size());
    if (!CryptHashCertificate2(L"SHA384", 0, nullptr, cert->pbCertEncoded, cert->cbCertEncoded,
                               reinterpret_cast<BYTE *>(id.data()), &size) || size != id.size()) return {};
    const auto bytes = [](const CRYPT_DATA_BLOB &value) {
        return QByteArray(reinterpret_cast<const char *>(value.pbData), value.cbData);
    };
    return pades::certReference(id, bytes(cert->pCertInfo->Issuer), bytes(cert->pCertInfo->SerialNumber));
}

DWORD chainFlags(bool fetchRevocation)
{
    return CERT_CHAIN_OPT_IN_WEAK_SIGNATURE | (fetchRevocation ?
        (CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE | CERT_CHAIN_DISABLE_AIA |
         CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | CERT_CHAIN_REVOCATION_ACCUMULATIVE_TIMEOUT) : offlineFlags);
}

struct TimeToken {
    PCRYPT_TIMESTAMP_CONTEXT token = nullptr;
    PCCERT_CONTEXT signer = nullptr;
    HCERTSTORE store = nullptr;
    ~TimeToken() {
        if (signer) CertFreeCertificateContext(signer);
        if (store) CertCloseStore(store, 0);
        if (token) CryptMemFree(token);
    }
    bool trusted(HCERTSTORE supplemental = nullptr, bool requested = false, bool fetchRevocation = false) const {
        if (!signer || !store || !token || !token->pTimeStamp) return false;
        const auto &stamp = *token->pTimeStamp;
        if (stamp.dwVersion != TIMESTAMP_VERSION || !stamp.pszTSAPolicyId || !*stamp.pszTSAPolicyId ||
            !stamp.HashAlgorithm.pszObjId || !stamp.SerialNumber.cbData) return false;
        const QByteArray algorithm(stamp.HashAlgorithm.pszObjId);
        if (requested && algorithm != szOID_NIST_sha384) return false;
        if (algorithm == szOID_OIWSEC_sha1 || algorithm == szOID_RSA_MD5) return false;
        auto *at = &token->pTimeStamp->ftTime;
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const auto ticks = [](FILETIME t) { return (quint64(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        if (ticks(*at) > ticks(now) + 300000000ULL ||
            (requested && ticks(now) > ticks(*at) + 3000000000ULL) ||
            CertVerifyTimeValidity(at, signer->pCertInfo)) return false;
        auto *info = signer->pCertInfo;
        auto *ext = CertFindExtension(szOID_ENHANCED_KEY_USAGE, info->cExtension, info->rgExtension);
        if (!ext || !ext->fCritical) return false;
        DWORD length = 0;
        if (!CertGetEnhancedKeyUsage(signer, CERT_FIND_EXT_ONLY_ENHKEY_USAGE_FLAG, nullptr, &length)
            || length > 65536 || length < sizeof(CERT_ENHKEY_USAGE)) return false;
        QByteArray buf(length, Qt::Uninitialized);
        auto *usage = reinterpret_cast<PCERT_ENHKEY_USAGE>(buf.data());
        if (!CertGetEnhancedKeyUsage(signer, CERT_FIND_EXT_ONLY_ENHKEY_USAGE_FLAG, usage, &length) ||
            usage->cUsageIdentifier != 1 || std::strcmp(usage->rgpszUsageIdentifier[0], szOID_PKIX_KP_TIMESTAMP_SIGNING))
            return false;
        CERT_CHAIN_PARA params{};
        params.cbSize = sizeof(params);
        params.dwUrlRetrievalTimeout = 10000;
        params.RequestedUsage.Usage = *usage;
        PCCERT_CHAIN_CONTEXT chain = nullptr;
        auto combined = CertOpenStore(CERT_STORE_PROV_COLLECTION, 0, 0, 0, nullptr);
        if (!combined) return false;
        const auto close = qScopeGuard([&] { CertCloseStore(combined, 0); });
        if (!CertAddStoreToCollection(combined, store, 0, 0) ||
            (supplemental && !CertAddStoreToCollection(combined, supplemental, 0, 0))) return false;
        if (!CertGetCertificateChain(nullptr, signer, at, combined, &params, chainFlags(fetchRevocation), nullptr, &chain)) return false;
        const auto cleanup = qScopeGuard([&] { CertFreeCertificateChain(chain); });
        CERT_CHAIN_POLICY_PARA policy{};
        policy.cbSize = sizeof(policy);
        CERT_CHAIN_POLICY_STATUS status{};
        status.cbSize = sizeof(status);
        return !chain->TrustStatus.dwErrorStatus &&
            CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_BASE, chain, &policy, &status) && !status.dwError;
    }
};

QByteArray messageParam(HCRYPTMSG msg, DWORD param)
{
    DWORD size = 0;
    if (!CryptMsgGetParam(msg, param, 0, nullptr, &size) || !size || size > (8u << 20)) return {};
    QByteArray result(size, Qt::Uninitialized);
    if (!CryptMsgGetParam(msg, param, 0, result.data(), &size)) return {};
    result.resize(size);
    return result;
}

// Preserve available intermediate certificates and cached CRLs. OCSP-only
// issuers may not supply a CRL. Absence is reported separately from trust.
void retainEvidence(HCRYPTMSG msg, PCCERT_CONTEXT cert, HCERTSTORE store, DWORD &budget, bool fetchRevocation)
{
    CERT_CHAIN_PARA params{};
    params.cbSize = sizeof(params);
    params.dwUrlRetrievalTimeout = 10000;
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    if (!CertGetCertificateChain(nullptr, cert, nullptr, store, &params, chainFlags(fetchRevocation), nullptr, &chain)) return;
    const auto cleanup = qScopeGuard([&] { CertFreeCertificateChain(chain); });
    if (chain->TrustStatus.dwErrorStatus || !chain->cChain) return;
    auto *path = chain->rgpChain[0];
    auto add = [&](DWORD action, DWORD size, BYTE *data) {
        CRYPT_DATA_BLOB blob{size, data};
        if (size && size <= budget && CryptMsgControl(msg, 0, action, &blob)) budget -= size;
    };
    for (DWORD i = 0; i + 1 < path->cElement; ++i) {
        auto *el = path->rgpElement[i];
        auto *issuer = el->pCertContext;
        if (i) add(CMSG_CTRL_ADD_CERT, issuer->cbCertEncoded, issuer->pbCertEncoded);
        auto *rev = el->pRevocationInfo;
        if (!rev || !rev->pCrlInfo) continue;
        for (auto *crl : {rev->pCrlInfo->pBaseCrlContext, rev->pCrlInfo->pDeltaCrlContext})
            if (crl) add(CMSG_CTRL_ADD_CRL, crl->cbCrlEncoded, crl->pbCrlEncoded);
    }
}

bool attachTimeStamp(BYTE *data, DWORD &size, DWORD capacity, const std::wstring &url,
                     PCCERT_CONTEXT cert, bool fetchRevocation)
{
    CRYPT_DATA_BLOB input{size, data};
    HCRYPTMSG msg = nullptr;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &input, CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED,
                          CERT_QUERY_FORMAT_FLAG_BINARY, 0, nullptr, nullptr, nullptr, nullptr, &msg, nullptr)) return false;
    const auto close = qScopeGuard([&] { CryptMsgClose(msg); });
    const auto raw = messageParam(msg, CMSG_SIGNER_INFO_PARAM);
    if (raw.size() < qsizetype(sizeof(CMSG_SIGNER_INFO))) return false;
    const auto &signature = reinterpret_cast<const CMSG_SIGNER_INFO *>(raw.constData())->EncryptedHash;
    if (!signature.cbData || !signature.pbData) return false;
    TimeToken reply;
    CRYPT_TIMESTAMP_PARA params{};
    params.fRequestCerts = TRUE;
    auto nonce = QUuid::createUuid().toRfc4122();
    nonce[15] = char((uchar(nonce[15]) & 63) | 64);
    params.Nonce = {DWORD(nonce.size()), reinterpret_cast<BYTE *>(nonce.data())};
    if (!CryptRetrieveTimeStamp(url.c_str(), TIMESTAMP_VERIFY_CONTEXT_SIGNATURE | TIMESTAMP_NO_AUTH_RETRIEVAL,
                                12000, szOID_NIST_sha384, &params, signature.pbData, signature.cbData,
                                &reply.token, &reply.signer, &reply.store) ||
        !reply.trusted(nullptr, true, fetchRevocation)) return false;
    const auto &returned = reply.token->pTimeStamp->Nonce;
    if (returned.cbData != params.Nonce.cbData || !returned.pbData ||
        std::memcmp(returned.pbData, params.Nonce.pbData, returned.cbData) || reply.token->cbEncoded > capacity / 2)
        return false;
    CRYPT_ATTR_BLOB value{reply.token->cbEncoded, reply.token->pbEncoded};
    CRYPT_ATTRIBUTE attr{const_cast<char *>(signatureStampOid), 1, &value};
    CMSG_CTRL_ADD_SIGNER_UNAUTH_ATTR_PARA append{};
    append.cbSize = sizeof(append);
    if (!CryptEncodeObjectEx(encoding, PKCS_ATTRIBUTE, &attr, CRYPT_ENCODE_ALLOC_FLAG, nullptr,
                             &append.blob.pbData, &append.blob.cbData)) return false;
    const auto freeAttr = qScopeGuard([&] { LocalFree(append.blob.pbData); });
    if (!CryptMsgControl(msg, 0, CMSG_CTRL_ADD_SIGNER_UNAUTH_ATTR, &append)) return false;
    DWORD budget = capacity / 2 - 65536;
    retainEvidence(msg, cert, cert->hCertStore, budget, fetchRevocation);
    retainEvidence(msg, reply.signer, reply.store, budget, false);
    size = capacity;
    return CryptMsgGetParam(msg, CMSG_ENCODED_MESSAGE, 0, data, &size) && size > 0 && size <= capacity;
}

struct StampReport { QString message; bool trusted = false; FILETIME time{}; };
StampReport inspectTimeStamp(HCRYPTMSG msg, HCERTSTORE certificates)
{
    const auto raw = messageParam(msg, CMSG_SIGNER_INFO_PARAM);
    const StampReport invalid{uiTr("时间戳无效或无法解析")};
    if (raw.size() < qsizetype(sizeof(CMSG_SIGNER_INFO))) return invalid;
    auto *signer = reinterpret_cast<const CMSG_SIGNER_INFO *>(raw.constData());
    auto &attrs = signer->UnauthAttrs;
    const CRYPT_ATTR_BLOB *token = nullptr;
    for (DWORD i = 0; i < attrs.cAttr; ++i) {
        const auto &item = attrs.rgAttr[i];
        if (!item.pszObjId || std::strcmp(item.pszObjId, signatureStampOid)) continue;
        if (token || item.cValue != 1 || !item.rgValue) return invalid;
        token = item.rgValue;
    }
    if (!token) return {uiTr("未附带 RFC 3161 签名时间戳")};
    TimeToken proof;
    const auto &signature = signer->EncryptedHash;
    if (!signature.cbData || !token->cbData ||
        !CryptVerifyTimeStampSignature(token->pbData, token->cbData, signature.pbData, signature.cbData,
                                       certificates, &proof.token, &proof.signer, &proof.store)) return invalid;
    if (!proof.trusted(certificates)) return {uiTr("时间戳签名匹配，未能确认时间戳机构信任或吊销状态")};
    auto time = proof.token->pTimeStamp->ftTime;
    const auto ticks = (quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    const auto when = QDateTime::fromMSecsSinceEpoch(qint64(ticks / 10000) - 11644473600000LL, Qt::UTC);
    return {uiTr("可信时间戳  %1 · %2").arg(when.toString(Qt::ISODate), label(proof.signer))
            + uiTr("\n时间戳策略  %1").arg(QString::fromLatin1(proof.token->pTimeStamp->pszTSAPolicyId)), true, time};
}

// Serial number is only a candidate selector. Windows verifies the issuer,
// response signature and validity. Never mutate a system certificate context.
bool supplyOcsp(PCCERT_CONTEXT signer, CRYPT_DATA_BLOB encoded, FILETIME &latest)
{
    DWORD size = 0;
    POCSP_RESPONSE_INFO response = nullptr;
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, OCSP_RESPONSE, encoded.pbData, encoded.cbData,
                             CRYPT_DECODE_ALLOC_FLAG, nullptr, &response, &size)) return false;
    const auto drop = qScopeGuard([&] { LocalFree(response); });
    if (response->dwStatus != OCSP_SUCCESSFUL_RESPONSE || !response->pszObjId ||
        std::strcmp(response->pszObjId, szOID_PKIX_OCSP_BASIC_SIGNED_RESPONSE)) return false;
    POCSP_BASIC_SIGNED_RESPONSE_INFO basic = nullptr;
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, OCSP_BASIC_SIGNED_RESPONSE, response->Value.pbData,
                             response->Value.cbData, CRYPT_DECODE_ALLOC_FLAG, nullptr, &basic, &size)) return false;
    const auto dropBasic = qScopeGuard([&] { LocalFree(basic); });
    POCSP_BASIC_RESPONSE_INFO info = nullptr;
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, OCSP_BASIC_RESPONSE, basic->ToBeSigned.pbData,
                             basic->ToBeSigned.cbData, CRYPT_DECODE_ALLOC_FLAG, nullptr, &info, &size)) return false;
    const auto dropInfo = qScopeGuard([&] { LocalFree(info); });
    if (info->cResponseEntry > 1024) return false;
    for (DWORD i = 0; i < info->cResponseEntry; ++i) {
        auto &entry = info->rgResponseEntry[i];
        if (!CertCompareIntegerBlob(&entry.CertId.SerialNumber, &signer->pCertInfo->SerialNumber) ||
            CompareFileTime(&entry.ThisUpdate, &latest) <= 0) continue;
        if (!CertSetCertificateContextProperty(signer, CERT_OCSP_RESPONSE_PROP_ID,
                                               CERT_SET_PROPERTY_INHIBIT_PERSIST_FLAG, &encoded)) return false;
        latest = entry.ThisUpdate;
        return true;
    }
    return false;
}

struct Evidence { int certs = 0, lists = 0; bool ocsp = false; };
Evidence addDss(fz_context *ctx, pdf_document *doc, HCERTSTORE store, PCCERT_CONTEXT signer)
{
    auto *dss = get(ctx, get(ctx, MU(pdf_trailer(ctx, doc)), "Root"), "DSS");
    if (!dss) return {};
    size_t budget = 16u << 20;
    enum Kind { Certificates, Lists, Responses };
    FILETIME latest{};
    auto load = [&](const char *key, Kind kind) {
        auto *array = get(ctx, dss, key);
        const int count = array ? MU(pdf_array_len(ctx, array)) : 0;
        if (count > 64) throw QString();
        int accepted = 0;
        for (int i = 0; i < count; ++i) {
            auto *entry = MU(pdf_array_get(ctx, array, i));
            auto *stream = MU(pdf_open_stream(ctx, entry));
            const auto close = qScopeGuard([&] { fz_drop_stream(ctx, stream); });
            const auto limit = qMin<size_t>(budget, kind == Lists ? 4u << 20 : 256u << 10);
            QByteArray buf(qsizetype(limit + 1), Qt::Uninitialized);
            auto *data = reinterpret_cast<BYTE *>(buf.data());
            const auto length = MU(fz_read(ctx, stream, data, limit + 1));
            if (!length || length > limit) throw QString();
            budget -= length;
            if (kind == Responses) {
                if (supplyOcsp(signer, {DWORD(length), data}, latest)) ++accepted;
                continue;
            }
            const BOOL ok = kind == Certificates
                ? CertAddEncodedCertificateToStore(store, encoding, data, DWORD(length), CERT_STORE_ADD_NEW, nullptr)
                : CertAddEncodedCRLToStore(store, encoding, data, DWORD(length), CERT_STORE_ADD_NEW, nullptr);
            if (ok) ++accepted;
        }
        return accepted;
    };
    return {load("Certs", Certificates), load("CRLs", Lists), load("OCSPs", Responses) > 0};
}

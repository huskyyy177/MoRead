"""PAdES validation and optional RFC 3161 document timestamp renewal.

All PKIX, CMS, proof-of-existence and past validation is delegated to the
versions of pyHanko & pyhanko-certvalidator pinned in document-wheels.json.
Only an explicitly requested renewal can ask the host for one TSA response.
"""
from base64 import b64decode
from binascii import unhexlify
from dataclasses import replace
from datetime import datetime, timezone, timedelta
from io import BytesIO
import os

from asn1crypto import cms, core, crl, ocsp, pem, tsp, x509
from pyhanko.pdf_utils import generic
from pyhanko.pdf_utils.reader import PdfFileReader, HistoricalResolver
from pyhanko.pdf_utils.incremental_writer import IncrementalPdfFileWriter
from pyhanko.sign.fields import enumerate_sig_fields
from pyhanko.sign.validation import ades, generic_cms
from pyhanko.sign.validation.dss import DocumentSecurityStore
from pyhanko.sign.validation.pdf_embedded import report_seed_value_validation
from pyhanko.sign.validation.policy_decl import (
    CertificateFetchingRule, PdfSignatureValidationSpec, RevinfoOnlineFetchingRule,
    RevocationInfoGatheringSpec, SignatureValidationSpec, LocalKnowledge)
from pyhanko.sign.validation.settings import KeyUsageConstraints
from pyhanko.sign.validation.status import SignatureCoverageLevel
from pyhanko.sign.signers.pdf_signer import PdfTimeStamper
from pyhanko.sign.timestamps.api import TimeStamper
from pyhanko_certvalidator.context import CertValidationPolicySpec
from pyhanko_certvalidator.ltv.poe import POEType
from pyhanko_certvalidator.ltv.types import ValidationTimingInfo
from pyhanko_certvalidator.policy_decl import CertRevTrustPolicy, RevocationCheckingPolicy, RevocationCheckingRule
from pyhanko_certvalidator.registry import SimpleTrustManager
from pyhanko_certvalidator.revinfo.archival import CRLContainer, OCSPContainer

from archive_policy import can_publish, conclusion, profile

UTC = timezone.utc
SKEW = timedelta(seconds=30)
NO_NETWORK = RevocationInfoGatheringSpec(
    online_fetching_rule=RevinfoOnlineFetchingRule.LOCAL_ONLY,
    certificate_fetching_rule=CertificateFetchingRule.NEVER_FETCH)
REQUIRE = RevocationCheckingRule.CRL_OR_OCSP_REQUIRED
SIGN_EKU = {'microsoft_document_signing', 'adobe_authentic_documents_trust', '1.3.6.1.5.5.7.3.36'}
LIMIT_SIGNATURES = 64
LIMIT_REVISIONS = 512


def extract(raw, kinds):
    if not raw:
        raise ValueError("Empty validation material")
    if pem.detect(raw):
        count = 0
        for kind, _, data in pem.unarmor(raw, multiple=True):
            count += 1
            if kind not in kinds or count > 512:
                raise ValueError("Unexpected PEM type or too many objects")
            yield data
        if not count:
            raise ValueError("No matching PEM object")
    else:
        yield raw


def policy(request, ca_file):
    custom = []
    if ca_file is not None:
        for data in extract(ca_file, {'CERTIFICATE', 'X509 CERTIFICATE'}):
            cert = x509.Certificate.load(data, strict=True)
            usage = cert.key_usage_value
            if not cert.ca or (usage is not None and 'key_cert_sign' not in usage.native):
                raise ValueError("A trust anchor must be a CA certificate, not a signer or TSA leaf")
            custom.append(cert)

    def build(anchors, usages):
        certs = []
        if ca_file is not None:
            for cert in custom:
                eku = cert.extended_key_usage_value
                if eku is None or set(eku.native) & (usages | {'any_extended_key_usage'}):
                    certs.append(cert)
        else:
            for anchor in anchors:
                try:
                    certs.append(x509.Certificate.load(b64decode(anchor, validate=True), strict=True))
                except ValueError:
                    continue
        # A CA bundle may intentionally cover only a timestamp authority.
        # Pass an explicit empty list for an unsupported purpose. In this
        # library only None would fall back to the machine's TLS roots.
        return CertValidationPolicySpec(
            trust_manager=SimpleTrustManager.build(trust_roots=certs),
            revinfo_policy=CertRevTrustPolicy(RevocationCheckingPolicy(REQUIRE, REQUIRE)),
            time_tolerance=SKEW)

    return PdfSignatureValidationSpec(signature_validation_spec=SignatureValidationSpec(
        cert_validation_policy=build(request['signRoots'], SIGN_EKU),
        ts_cert_validation_policy=build(request['timeRoots'], {'time_stamping'}),
        revinfo_gathering_policy=NO_NETWORK,
        key_usage_settings=KeyUsageConstraints(
            key_usage={'non_repudiation', 'digital_signature'},
            extd_key_usage=SIGN_EKU, explicit_extd_key_usage_required=False)))


def iso(moment):
    return moment.astimezone(UTC).isoformat(timespec='seconds') if moment else ''


def error_text(exc):
    return (type(exc).__name__ + ' · ' + str(exc)).replace('\n', ' ')[:600]


def dss_counts(handler):
    result = dict(certs=0, crls=0, ocsps=0, vri=0)
    if '/DSS' not in handler.root:
        return result
    dss = handler.root['/DSS']
    if not isinstance(dss, generic.DictionaryObject):
        raise ValueError("Invalid DSS")
    for key, name in (('certs', '/Certs'), ('crls', '/CRLs'), ('ocsps', '/OCSPs'), ('vri', '/VRI')):
        if name not in dss:
            continue
        values = dss[name]  # Dereference array/dictionary objects as well as /DSS.
        expected = generic.DictionaryObject if name == '/VRI' else generic.ArrayObject
        if not isinstance(values, expected) or len(values) > 4096:
            raise ValueError("Invalid or oversized DSS collection")
        result[key] = len(values)
    return result


def fields(handler, history=None, revision=None):
    result = {}
    for name, value, field in enumerate_sig_fields(handler, filled_status=True):
        if not isinstance(value, generic.IndirectObject) or name in result or len(result) >= LIMIT_SIGNATURES:
            raise ValueError("Ambiguous, direct or excessive signature fields")
        obj = value.get_object()
        is_ts = obj.get('/Type', '/Sig') == '/DocTimeStamp'
        allowed = ('/ETSI.RFC3161',) if is_ts else ('/ETSI.CAdES.detached', '/adbe.pkcs7.detached')
        if obj.get('/Type', '/Sig') not in ('/Sig', '/DocTimeStamp') or obj.get('/SubFilter') not in allowed:
            raise ValueError("Unsupported signature or timestamp format")
        if history is not None and history.get_last_change(value.reference) > revision:
            raise ValueError("A signed value was rewritten in a later revision")
        result[name] = (field.idnum, field.generation, value.idnum, value.generation)
    return result


def check_container(sig):
    """Check that the only gap in this revision is this exact /Contents."""
    parts = sig.byte_range
    if len(parts) != 4 or any(not isinstance(n, generic.NumberObject) for n in parts):
        raise ValueError("Invalid signature byte ranges")
    first, end, restart, length = map(int, parts)
    data = sig.pkcs7_content
    if (first or end < 8 or length <= 0 or len(data) > 8 << 20 or
            restart - end != len(data) * 2 + 2):
        raise ValueError("Unexpected contents exclusion")
    stream = sig.reader.stream
    pos = stream.tell()
    try:
        stream.seek(0, 2)
        if restart + length > stream.tell():
            raise ValueError("Signature extends beyond the PDF")
        stream.seek(end)
        gap = stream.read(restart - end)
        if not gap.startswith(b'<') or not gap.endswith(b'>') or unhexlify(gap[1:-1]) != data:
            raise ValueError("Excluded data does not equal the embedded signature")
        stream.seek(max(0, restart + length - 1024))
        if not stream.read(min(1024, restart + length)).rstrip().endswith(b'%%EOF'):
            raise ValueError("Signature ends outside a PDF revision")
    finally:
        stream.seek(pos)
    message = cms.ContentInfo.load(data)
    der = message.dump()
    if (message['content_type'].native != 'signed_data' or not data.startswith(der) or
            any(data[len(der):]) or len(sig.signed_data['signer_infos']) != 1):
        raise ValueError("Unexpected CMS contents or padding")
    if sig.sig_object_type == '/Sig':
        content = sig.signed_data['encap_content_info']
        if content['content_type'].native != 'data' or content['content'].native is not None:
            raise ValueError("A detached signature is required")


def preflight(reader):
    if reader.encrypted:
        raise ValueError("Encrypted PDF")
    count = reader.xrefs.total_revisions
    if not 1 <= count <= LIMIT_REVISIONS:
        raise ValueError("Too many incremental updates")
    current = fields(reader)
    # The library normally skips unsupported subfilters. Inspect the complete
    # form history first, so that a removed or replaced field cannot disappear
    # from an otherwise successful document-wide verdict.
    previous = {}
    for revision in range(count - 1):
        historical = fields(HistoricalResolver(reader, revision), reader.xrefs, revision)
        if any(historical.get(k) != v for k, v in previous.items()):
            raise ValueError("An earlier signature was removed or replaced")
        previous = historical
    if any(current.get(k) != v for k, v in previous.items()):
        raise ValueError("An earlier signature was removed or replaced")
    entries = reader.embedded_signatures
    if len(entries) != len(current) or len({s.signed_revision for s in entries}) != len(entries):
        raise ValueError("Unrecognised signature or duplicate signed revision")
    for sig in entries:
        check_container(sig)
    return entries


def inspect_tst(signed_data, cert, now):
    if len(signed_data['signer_infos']) != 1:
        raise ValueError("Ambiguous timestamp signer")
    content = signed_data['encap_content_info']
    if content['content_type'].native != 'tst_info':
        raise ValueError("Expected RFC 3161 TSTInfo")
    data = content['content'].parsed
    at = data['gen_time'].native
    if data['version'].native != 'v1' or at > now + SKEW or not cert.not_valid_before <= at <= cert.not_valid_after:
        raise ValueError("Invalid timestamp version or generation time")
    if data['serial_number'].native < 0 or any(ext['critical'].native for ext in data['extensions']):
        raise ValueError("Invalid serial number or unsupported critical TSTInfo extension")
    if data['accuracy'].native is not None:
        accuracy = data['accuracy']
        if ((accuracy['seconds'].native or 0) < 0 or any(
                accuracy[part].native is not None and not 1 <= accuracy[part].native <= 999
                for part in ('millis', 'micros'))):
            raise ValueError("Invalid timestamp accuracy")
    ext = [v for v in cert['tbs_certificate']['extensions'] if v['extn_id'].native == 'extended_key_usage']
    if len(ext) != 1 or not ext[0]['critical'].native or ext[0]['extn_value'].parsed.native != ['time_stamping']:
        raise ValueError("Invalid TSA certificate extended key usage")
    if generic_cms.get_signing_cert_attr(signed_data['signer_infos'][0]['signed_attrs']) is None:
        raise ValueError("Missing TSA signing certificate reference")
    return data


def stamp_info(sig, now):
    obj = sig.sig_object
    cert = sig.signer_cert
    data = inspect_tst(sig.signed_data, cert, now)
    info = sig.summarise_integrity_info()
    if (obj.get('/SubFilter') != '/ETSI.RFC3161' or '/Filter' not in obj or obj.get('/V', 0) != 0
            or any(key in obj for key in ('/Cert', '/Reference', '/Changes', '/R', '/Prop_AuthTime', '/Prop_AuthType'))):
        raise ValueError("Nonconforming DocTimeStamp dictionary")
    if info['coverage'] < SignatureCoverageLevel.ENTIRE_REVISION or info['docmdp_ok'] is not True:
        raise ValueError("Incomplete coverage or forbidden modification after a timestamp")
    return dict(revision=sig.signed_revision + 1, field=str(sig.field_name)[:200],
                issuer=cert.subject.human_friendly[:500], time=iso(data['gen_time'].native),
                tsaExpires=iso(cert.not_valid_after), coverage=info['coverage'].name,
                policy=data['policy'].dotted, serial=str(data['serial_number'].native)[:120],
                algorithm=sig.external_md_algorithm, dss=dss_counts(HistoricalResolver(sig.reader, sig.signed_revision)))


def embedded_certs_and_crls(entries):
    """Carry relevant public CMS evidence forward into the next signed DSS."""
    for sig in entries:
        yield sig.signed_data
        for signed in (True, False):
            yield from generic_cms.extract_tst_data_iter(sig.signer_info, signed=signed)


def check_distrust(entries, knowledge, blocked):
    if not blocked:
        return
    certs = list(knowledge.known_certs)
    for sd in embedded_certs_and_crls(entries):
        certs.extend(c.chosen for c in sd['certificates'] if c.name == 'certificate')
    if any(c.dump() in blocked for c in certs):
        raise ValueError("The PDF contains a certificate explicitly distrusted by Windows")


def merge_knowledge(items):
    def unique(attribute, encoded):
        result = {}
        for collection in items:
            for obj in getattr(collection, attribute):
                result.setdefault(encoded(obj), obj)
        return list(result.values())
    return LocalKnowledge(
        known_certs=unique('known_certs', lambda c: c.dump()),
        known_ocsps=unique('known_ocsps', lambda c: (c.ocsp_response_data.dump(), c.index)),
        known_crls=unique('known_crls', lambda c: c.crl_data.dump()))


def baseline_signature(sig):
    attrs = [a['type'].native for a in sig.signer_info['signed_attrs']]
    obj = sig.sig_object
    return (obj.get('/SubFilter') == '/ETSI.CAdES.detached'
            and '/Filter' in obj and '/M' in obj and sig.self_reported_timestamp is not None
            and not any(k in obj for k in ('/Cert', '/R', '/Prop_AuthTime', '/Prop_AuthType'))
            and attrs.count('content_type') == attrs.count('message_digest') == 1
            and 'signing_time' not in attrs and 'adobe_revocation_info_archival' not in attrs
            and attrs.count('signing_certificate') + attrs.count('signing_certificate_v2') == 1)


def evidence_for_path(path, knowledge):
    """Require DSS evidence for each non-root certificate, not just a count.

    This is only an additional provenance check. pyHanko's mandatory CRL/OCSP
    policy determines issuer binding, freshness, status and authenticity.
    """
    if not path or not knowledge:
        return False
    chain = list(path.iter_certs(include_root=False))
    if not chain:
        return False
    for cert in chain:
        found = False
        for record in knowledge.known_crls:
            item = record.crl_data
            point = item.issuing_distribution_point_value
            if item.issuer == cert.issuer or (point and point['indirect_crl'].native):
                found = True
                break
        if not found:
            for record in knowledge.known_ocsps:
                response = record.extract_single_response()
                if response and response['cert_id']['serial_number'].native == cert.serial_number:
                    found = True
                    break
        if not found:
            return False
    return True


def signer_details(sig, verification, timing, protected, first_stamp):
    info = sig.summarise_integrity_info()
    status = verification.api_status
    sub = verification.ades_subindic
    ts = verification.signature_timestamp_status
    path = status.validation_path if status else None
    attached = list(generic_cms.extract_tst_data_iter(sig.signer_info, signed=False))
    ts_result = ts.ades_subindic.status.name if ts else ('INDETERMINATE' if attached else '')
    detail = str(verification.failure_msg or '')[:600]
    if len(attached) > 1:
        # pyHanko chooses the first successful result. Never report that as
        # validation of all of several ambiguous signature-time attributes.
        ts_result = 'INDETERMINATE'
        detail = 'Multiple signature timestamps'
    ts_time = None
    ts_issuer = ''
    ts_policy = ''
    if len(attached) == 1:
        cert = generic_cms.extract_certs_for_validation(attached[0]).signer_cert
        data = inspect_tst(attached[0], cert, timing.validation_time)
        ts_time = data['gen_time'].native
        ts_issuer = cert.subject.human_friendly[:500]
        ts_policy = data['policy'].dotted
        if first_stamp and ts_time > first_stamp + SKEW:
            detail, ts_result = 'Signature timestamp follows the archive timestamp', 'FAILED'
    covered = evidence_for_path(path, protected)
    if attached:
        covered = covered and evidence_for_path(getattr(getattr(ts, 'api_status', None), 'validation_path', None), protected)
    constraints = report_seed_value_validation(sig, path, timestamp_found=ts_result == 'PASSED') if path else {}
    constraint_error = constraints.get('seed_value_constraint_error')
    if constraint_error:
        detail = error_text(constraint_error)
    if sub.status.name == 'PASSED' and not path:
        raise ValueError("No certification path for an otherwise successful result")
    return dict(signer=sig.signer_cert.subject.human_friendly[:500], baseline=baseline_signature(sig),
                decision=sub.status.name, sub=sub.name, evidenceCovered=covered,
                path=[c.subject.human_friendly[:500] for c in path] if path else [],
                signerExpires=iso(sig.signer_cert.not_valid_after),
                integrity=bool(status and status.intact and status.valid and
                               info['coverage'] >= SignatureCoverageLevel.ENTIRE_REVISION),
                allowed=info['docmdp_ok'], coverage=info['coverage'].name,
                constraintError=bool(constraint_error),
                changes=status.modification_level.name if status and status.modification_level is not None else '',
                best=iso(verification.best_signature_time),
                oldest=iso(verification.oldest_evidence_record_timestamp),
                stampResult=ts_result, stampDetail=ts.ades_subindic.name if ts else '',
                stampTime=iso(ts_time), stampIssuer=ts_issuer, stampPolicy=ts_policy, detail=detail)


async def validate(reader, spec, progress, blocked=(), supplied=None):
    entries = preflight(reader)
    documents = [s for s in entries if s.sig_object_type == '/DocTimeStamp']
    signatures = [s for s in entries if s.sig_object_type == '/Sig']
    timing = ValidationTimingInfo.now(tz=UTC)
    result = dict(stamps=[], signatures=[], chain=False, sealed=False, dss=dss_counts(reader),
                  revisions=reader.xrefs.total_revisions, checked=iso(timing.validation_time),
                  validation='AdES-LTA', revocation='CRL_OR_OCSP_REQUIRED', offline=True)
    total = len(signatures) + int(bool(documents))
    current = ades._dss_to_local_knowledge(reader=reader)
    supplemental = LocalKnowledge()
    if supplied is not None:
        certs, crls, ocsps = supplied
        result['supplemental'] = dict(certs=len(certs), crls=len(crls), ocsps=len(ocsps))
        supplemental = LocalKnowledge(
            known_certs=certs, known_crls=[CRLContainer(crl_data=c) for c in crls],
            known_ocsps=[item for ocsp_response in ocsps for item in OCSPContainer.load_multi(ocsp_response)])
        if spec is not None:
            spec = replace(spec, signature_validation_spec=replace(
                spec.signature_validation_spec, local_knowledge=supplemental))
    check_distrust(entries, merge_knowledge([current, supplemental]), blocked)
    protected = None
    evidence = []
    if documents:
        result['stamps'] = [
            dict(field=str(d.field_name)[:200], revision=d.signed_revision + 1, decision='INDETERMINATE')
            for d in documents]
        try:
            # Do not accept AdES current-time fallback as a valid archive.
            # Check every DocTimeStamp, including on timestamp-only PDFs.
            evidence = ades._build_prima_facie_poe_index_from_pdf_timestamps(
                reader, include_content_ts=False, diff_policy=spec.diff_policy)
            history = []
            for item, doc in zip(result['stamps'], documents):
                item.update(stamp_info(doc, timing.validation_time))
                history.append(ades._dss_to_local_knowledge(HistoricalResolver(reader, doc.signed_revision)))
            if ([e.pdf_revision for e in evidence] != [d.signed_revision for d in documents]
                    or any(a.timestamp_dt > b.timestamp_dt for a, b in zip(evidence, evidence[1:]))):
                raise ValueError("Missing or out-of-order archive timestamps")
            protected = merge_knowledge(history)
            check_distrust(entries, protected, blocked)
            extended = replace(spec.signature_validation_spec,
                               local_knowledge=merge_knowledge([current, protected, supplemental]))
            proofs = await ades._validate_prima_facie_poe(evidence, extended, timing)
            # A signature timestamp is inside its parent's /Contents, so only
            # a *later*, validated document timestamp can prove its existence.
            # Keep those proofs for expired TSA certificates during past validation.
            for sig in signatures:
                archive = next((e for e in evidence if e.pdf_revision > sig.signed_revision), None)
                if archive is None:
                    continue
                for token in generic_cms.extract_tst_data_iter(sig.signer_info, signed=False):
                    for signer in token['signer_infos']:
                        proofs.register(signer['signature'].native, POEType.VALIDATION, archive.timestamp_dt)
                    for cert in token['certificates']:
                        if cert.name == 'certificate':
                            proofs.register(cert.chosen, POEType.VALIDATION, archive.timestamp_dt)
            # Only signed historical revisions establish existence in the past.
            # An independently provided CRL is usable at validation time only.
            facts = replace(merge_knowledge([protected, supplemental]), known_poes=list(proofs))
            spec = replace(spec, signature_validation_spec=replace(
                spec.signature_validation_spec, local_knowledge=facts))
            result['chain'] = True
            result['sealed'] = (documents[-1].coverage == SignatureCoverageLevel.ENTIRE_FILE
                                and documents[-1].signed_revision + 1 == result['revisions'])
            for item in result['stamps']:
                item['decision'] = 'PASSED'
        except Exception as exc:
            code = getattr(exc, 'ades_subindication', None)
            result['chainError'] = error_text(exc)
            result['chainDetail'] = code.name if code else ''
        progress(1, total)
    for i, sig in enumerate(signatures):
        row = dict(revision=sig.signed_revision + 1, field=str(sig.field_name)[:200],
                   format=str(sig.sig_object.get('/SubFilter')), decision='INDETERMINATE')
        try:
            verification = await ades.ades_lta_validation(sig, spec, timing_info=timing)
            first = next((e.timestamp_dt for e in evidence if e.pdf_revision > sig.signed_revision), None)
            row.update(signer_details(sig, verification, timing, protected, first))
        except Exception as exc:
            row['detail'] = error_text(exc)
        row['profile'] = profile(row, result['stamps'], result['chain'])
        if row['profile'] == 'LTA' and supplied is not None:
            row['profile'] = 'SUPPLEMENTED'
        result['signatures'].append(row)
        progress(i + 1 + int(bool(documents)), total)
    result['outcome'] = conclusion(result)
    result['lta'] = result['outcome'] == 'LTA'
    return result


class TimestampResponse(core.Sequence):
    # RFC 3161 section 2.4.2 permits rejection without a token.
    _fields = [('status', tsp.PKIStatusInfo), ('time_stamp_token', cms.ContentInfo, {'optional': True})]


def response_token(response, nonce, now):
    status = response['status']
    if status['status'].native not in ('granted', 'granted_with_mods') or status['fail_info'].native:
        raise ValueError("TSA refused request: " + str(status['status'].native) + ' ' +
                         str(status['fail_info'].native or '')[:120])
    token = response['time_stamp_token']
    if isinstance(token, core.Void) or token['content_type'].native != 'signed_data':
        raise ValueError("No signed timestamp token")
    signed_data = token['content']
    cert = generic_cms.extract_certs_for_validation(signed_data).signer_cert
    data = inspect_tst(signed_data, cert, now)
    if data['nonce'].native != nonce or data['message_imprint']['hash_algorithm']['algorithm'].native != 'sha384':
        raise ValueError("The TSA response does not correspond to this request")
    if data['gen_time'].native < now - timedelta(minutes=5):
        raise ValueError("Stale TSA response")
    # pyHanko binds the imprint to the actual ByteRange, and validates the
    # CMS signature, timestamp policy and certificate path before publication.
    return token


class RequestedTimestamp(TimeStamper):
    def __init__(self, send):
        super().__init__(include_nonce=True)
        self.send = send

    async def async_timestamp(self, message_digest, md_algorithm):
        if md_algorithm != 'sha384' or len(message_digest) != 48:
            raise ValueError("Unsupported timestamp request")
        nonce = bytearray(os.urandom(16))
        nonce[0] = (nonce[0] & 63) | 64
        reply = self.send(message_digest + bytes(nonce))
        return response_token(TimestampResponse.load(reply, strict=True), int.from_bytes(nonce, 'big'), datetime.now(UTC))


def material(entries, extras):
    certs, crls, ocsps = [], [], []
    for sd in embedded_certs_and_crls(entries):
        certs.extend(c.chosen for c in sd['certificates'] if c.name == 'certificate')
        crls.extend(r.chosen for r in sd['crls'] if r.name == 'crl')
    for name, raw in extras.items():
        if name.startswith('crl'):
            crls.extend(crl.CertificateList.load(d, strict=True) for d in extract(raw, {'X509 CRL', 'CRL'}))
        elif name.startswith('ocsp'):
            for data in extract(raw, {'OCSP RESPONSE'}):
                item = ocsp.OCSPResponse.load(data, strict=True)
                if item['response_status'].native != 'successful' or not item.basic_ocsp_response:
                    raise ValueError("Not a successful OCSP response")
                ocsps.append(item)
        elif name.startswith('cert'):
            certs.extend(x509.Certificate.load(d, strict=True) for d in extract(raw, {'CERTIFICATE', 'X509 CERTIFICATE'}))
        else:
            raise ValueError("Unexpected validation material")
    if len(certs) + len(crls) + len(ocsps) > 4096:
        raise ValueError("Too many validation objects")
    return certs, crls, ocsps


async def run(job, source, extras, progress, query):
    anchors = extras.pop('ca', None)
    blocked = [b64decode(c, validate=True) for c in job.get('denied', ())]
    if job['op'] == 'lta':
        reader = PdfFileReader(source, strict=True)
        supplied = material([], extras) if extras else None
        # An empty signature set has no certificate paths to build. Still
        # inspect the entire revision history for missing/removed fields.
        spec = policy(job, anchors) if fields(reader) or anchors is not None else None
        return await validate(reader, spec, progress, blocked, supplied), None
    if job['op'] != 'stamp':
        raise ValueError("Invalid operation")
    spec = policy(job, anchors)
    writer = IncrementalPdfFileWriter(source, strict=True)
    entries = preflight(writer.prev)
    previous = len(entries)
    if previous >= LIMIT_SIGNATURES or writer.prev.xrefs.total_revisions >= LIMIT_REVISIONS:
        raise ValueError("No further archive revisions allowed")
    certs, crls, ocsps = material(entries, extras)
    if certs or crls or ocsps:
        DocumentSecurityStore.supply_dss_in_writer(writer, None, certs=certs, crls=crls, ocsps=ocsps)
    if not any(dss_counts(writer)[k] for k in ('crls', 'ocsps')):
        raise ValueError("No revocation evidence. Supply current CRLs or OCSP responses for the TSA and signers.")
    output = BytesIO()
    # Reserve once. Do not send a dummy request or an automatic retry.
    await PdfTimeStamper(RequestedTimestamp(query)).async_timestamp_pdf(
        writer, 'sha384', bytes_reserved=262144, output=output)
    output.seek(0)
    reader = PdfFileReader(output, strict=True)
    report = await validate(reader, spec, progress, blocked)
    if not can_publish(report, previous):
        problem = next((s for s in report['signatures'] if s['profile'] not in ('LTA', 'CMS')), {})
        raise ValueError(report.get('chainError') or problem.get('detail') or problem.get('sub') or
                         'Timestamp trust or archive coverage could not be established')
    return report, output.getbuffer()

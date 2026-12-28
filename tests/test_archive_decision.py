"""Synthetic whole-file decisions, offline TSA rejection and DSS parsing.

Run with the embedded interpreter. No PDF signature, certificate or network
is used. The existing per-signature matrix lives in test_document_policy.py.
"""
from pyhanko.pdf_utils.generic import DictionaryObject, ArrayObject, NumberObject, pdf_name
from types import SimpleNamespace
from trust import (TimestampResponse, response_token, dss_counts, iso,
                   datetime, UTC, preflight, inspect_tst)
from archive_policy import can_publish, conclusion, profile


def expect_error(reason, operation):
    try:
        operation()
    except ValueError as exc:
        assert reason in str(exc), exc
    else:
        raise AssertionError(reason)


def result(*profiles, sealed=True, chain=True):
    report = dict(chain=chain, sealed=sealed, stamps=[{}] if chain else [],
                  signatures=[dict(profile=p) for p in profiles])
    report['outcome'] = conclusion(report)
    return report


assert result('LTA', 'LTA')['outcome'] == 'LTA'
assert result('LTA', 'INDETERMINATE')['outcome'] == 'INDETERMINATE'
assert result('LTA', 'CMS')['outcome'] == 'CMS'
assert result('LTA', sealed=False)['outcome'] == 'UNSEALED'
assert result('LTA', 'MODIFIED')['outcome'] == 'FAILED'
assert result('LTA', 'EVIDENCE_MISSING')['outcome'] == 'EVIDENCE_MISSING'
assert result()['outcome'] == 'TIMESTAMP_ONLY'
assert not can_publish(result('LTA', sealed=False), 1)
assert not can_publish(result('LTA', 'CMS'), 1)
assert can_publish(result('LTA', 'LTA'), 2)
assert not can_publish(result('LTA', 'FAILED'), 2)
assert not can_publish(result('LTA', 'INDETERMINATE'), 2)
broken = dict(result('LTA'), chain=False, chainError='untrusted')
assert conclusion(broken) == 'CHAIN_FAILED'
assert not can_publish(broken, 1)
assert result('LTA', chain=False)['outcome'] == 'NO_ARCHIVE'
assert result(chain=False)['outcome'] == 'UNSIGNED'

row = dict(revision=1, decision='PASSED', integrity=True, allowed=True,
           baseline=True, oldest='2026-03-01', stampResult='PASSED', evidenceCovered=True)
stamp = dict(revision=2, dss=dict(ocsps=2, crls=1), time='2026-03-01')
assert profile(dict(row, evidenceCovered=False), [stamp], True) == 'EVIDENCE_MISSING'
assert profile(dict(row, constraintError=True), [stamp], True) == 'INDETERMINATE'
assert profile(dict(row, oldest='2026-03-02'), [stamp], True) == 'INDETERMINATE'

dss = DictionaryObject({pdf_name('/OCSPs'): ArrayObject([NumberObject(1), NumberObject(2)]),
                        pdf_name('/VRI'): DictionaryObject({pdf_name('/Entry'): DictionaryObject()})})
holder = SimpleNamespace(root=DictionaryObject({pdf_name('/DSS'): dss}))
assert dss_counts(holder) == dict(certs=0, crls=0, ocsps=2, vri=1)
dss[pdf_name('/CRLs')] = NumberObject(7)
expect_error('Invalid or oversized', lambda: dss_counts(holder))
expect_error('Encrypted', lambda: preflight(SimpleNamespace(encrypted=True)))
expect_error('Too many incremental', lambda: preflight(SimpleNamespace(
    encrypted=False, xrefs=SimpleNamespace(total_revisions=513))))
# DER-encoded status-only RFC 3161 responses. Rejection, waiting, missing token.
for value, reason in ((2, 'rejection'), (3, 'waiting'), (0, 'No signed'), (1, 'No signed')):
    packet = TimestampResponse.load(b'\x30\x05\x30\x03\x02\x01' + bytes([value]), strict=True)
    expect_error(reason, lambda: response_token(packet, 1, datetime.now(UTC)))
expect_error('Ambiguous', lambda: inspect_tst({'signer_infos': []}, None, datetime.now(UTC)))
assert iso(datetime(2026, 12, 26, tzinfo=UTC)) == '2026-12-26T00:00:00+00:00'
print('Archive outcomes, publication gates, DSS types and RFC 3161 refusal handling passed')

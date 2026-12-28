"""Isolated provenance checks. No signatures, live keys, network or file I/O."""
from types import SimpleNamespace
from unittest.mock import patch

from pyhanko.pdf_utils.generic import DictionaryObject, IndirectObject, pdf_name
import trust
from archive_policy import can_publish, conclusion, profile


def rejected(message, func):
    try:
        func()
    except ValueError as exc:
        assert message in str(exc), exc
    else:
        raise AssertionError(message)


proof = dict(revision=4, dss=dict(ocsps=2, crls=0))
signer = dict(revision=3, integrity=True, allowed=True, decision='PASSED',
              stampResult='', baseline=True, oldest='2026-03-01')
assert profile(signer, [proof], True) == 'EVIDENCE_MISSING'
report = dict(signatures=[dict(profile='SUPPLEMENTED')], stamps=[proof], sealed=True, chain=True)
assert conclusion(report) == 'INDETERMINATE'
report.update(supplemental=dict(certs=2, ocsps=1, crls=0))
assert conclusion(report) == 'SUPPLEMENTED'
report.update(outcome='LTA')
assert not can_publish(report, 1)
report['signatures'].append(dict(profile='EVIDENCE_MISSING'))
assert conclusion(report) == 'EVIDENCE_MISSING'

# A PDF may keep the same reference but redefine its value at a later revision.
value = IndirectObject(21, 0, None)
field = SimpleNamespace(idnum=12, generation=0)
body = DictionaryObject({pdf_name('/Type'): pdf_name('/Sig'),
                         pdf_name('/SubFilter'): pdf_name('/ETSI.CAdES.detached')})
with patch.object(trust, 'enumerate_sig_fields', return_value=[('Test', value, field)]), \
        patch.object(IndirectObject, 'get_object', return_value=body):
    history = SimpleNamespace(get_last_change=lambda _: 2)
    rejected('rewritten', lambda: trust.fields(None, history, 1))
    assert trust.fields(None, history, 2) == {'Test': (12, 0, 21, 0)}

rejected('Unexpected validation material', lambda: trust.material([], {'pdf1': b'not a certificate'}))
rejected('Unexpected PEM', lambda: trust.material([], {
    'ocsp1': b'-----BEGIN CERTIFICATE-----\nAQI=\n-----END CERTIFICATE-----\n'}))
rejected('Empty validation material', lambda: trust.material([], {'crl1': b''}))
print('External evidence, absent provenance, rewritten fields and material boundaries passed')

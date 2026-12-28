"""Document-level decisions. No transport, crypto primitives or trust discovery."""


def profile(row, stamps, intact_chain):
    """AdES may still pass at the current time after discarding bad evidence."""
    if row.get('decision') != 'PASSED':
        return row.get('decision', 'INDETERMINATE')
    if not row.get('integrity') or row.get('allowed') is not True:
        return 'MODIFIED'
    if row.get('stampResult') not in ('PASSED', '') or row.get('constraintError'):
        return 'INDETERMINATE'
    if not row.get('baseline'):
        return 'CMS'
    later = [ts for ts in stamps if ts['revision'] > row['revision']]
    if later and not intact_chain:
        return 'INDETERMINATE'
    if not later or not row.get('oldest'):
        return 'NO_ARCHIVE'
    # Evidence for another signature, or an unsigned DSS appended after the
    # last archive stamp, cannot upgrade this signature to B-LTA.
    if not any(ts['dss']['ocsps'] + ts['dss']['crls'] for ts in later):
        return 'EVIDENCE_MISSING'
    if row.get('evidenceCovered') is not True:
        return 'EVIDENCE_MISSING'
    if any(ts.get('time') for ts in later) and row['oldest'] not in {ts.get('time') for ts in later}:
        return 'INDETERMINATE'
    return 'LTA'


def conclusion(report):
    """Return a single UI outcome without erasing any per-revision findings."""
    signatures = report['signatures']
    if any(s['profile'] in ('FAILED', 'MODIFIED') for s in signatures):
        return 'FAILED'
    if report.get('chainError') or (report['stamps'] and not report['chain']):
        return 'CHAIN_FAILED'
    if any(s['profile'] == 'INDETERMINATE' for s in signatures):
        return 'INDETERMINATE'
    if not signatures and not report['stamps']:
        return 'UNSIGNED'
    if report['chain'] and not report['sealed']:
        return 'UNSEALED'
    if not signatures:
        return 'TIMESTAMP_ONLY'
    if any(s['profile'] == 'EVIDENCE_MISSING' for s in signatures):
        return 'EVIDENCE_MISSING'
    if not report['chain']:
        return 'NO_ARCHIVE'
    if any(s['profile'] == 'CMS' for s in signatures):
        return 'CMS'
    if report['sealed'] and report['stamps']:
        profiles = {s['profile'] for s in signatures}
        if report.get('supplemental') and profiles <= {'LTA', 'SUPPLEMENTED'}:
            return 'SUPPLEMENTED'
        if profiles == {'LTA'}:
            return 'LTA'
    return 'INDETERMINATE'


def can_publish(report, previous_count):
    """A valid document timestamp is also meaningful for an unsigned PDF."""
    if report.get('supplemental') or not (report.get('sealed') and report.get('chain') and report.get('stamps')):
        return False
    if len(report['stamps']) + len(report['signatures']) != previous_count + 1:
        return False
    return (report['outcome'] in ('LTA', 'CMS', 'TIMESTAMP_ONLY')
            and all(s['profile'] in ('LTA', 'CMS') for s in report['signatures']))
